"""Exercise status, login, movement-driven chunk streaming, and concurrent sessions over TCP."""

import contextlib
import io
import json
import select
import socket
import struct
import subprocess
import sys


@contextlib.contextmanager
def running_server(executable):
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        port = probe.getsockname()[1]

    with subprocess.Popen(
        [executable, "--port", str(port)],
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    ) as server:
        try:
            assert select.select([server.stdout], [], [], 3)[0], "server did not start"
            line = server.stdout.readline()
            assert line.startswith(b"[SERVER] Listening"), line
            yield port
        finally:
            server.terminate()
            server.communicate(timeout=3)


def connect(port):
    return socket.create_connection(("127.0.0.1", port), timeout=2)


def handshake(port, next_state=1, version_low_byte=0xFF):
    # Protocol 767 by default, localhost, the selected port, and the requested state.
    return bytes([0x10, 0x00, version_low_byte, 0x05]) + (
        b"\x09localhost" + struct.pack(">HB", port, next_state)
    )


def frame(packet_id, payload=b""):
    assert len(payload) < 127
    return bytes([len(payload) + 1, packet_id]) + payload


def read_exact(stream, length):
    data = stream.read(length)
    assert len(data) == length, "truncated server response"
    return data


def read_var_int(stream):
    result = 0
    for shift in range(0, 35, 7):
        byte = read_exact(stream, 1)[0]
        result |= (byte & 0x7F) << shift
        if byte < 0x80:
            return result - (1 << 32) if result & (1 << 31) else result
    raise AssertionError("invalid VarInt in server response")


def read_packet(stream):
    body = io.BytesIO(read_exact(stream, read_var_int(stream)))
    return read_var_int(body), body


def read_string(stream):
    return read_exact(stream, read_var_int(stream)).decode("utf-8")


def expect_packet(stream, expected_id):
    packet_id, body = read_packet(stream)
    assert packet_id == expected_id, f"expected 0x{expected_id:02x}, got 0x{packet_id:02x}"
    return body


def check_status(stream):
    packet_id, body = read_packet(stream)
    assert packet_id == 0
    status = json.loads(read_exact(body, read_var_int(body)))
    assert status["version"] == {"name": "1.21.1", "protocol": 767}
    assert status["players"] == {"max": 20, "online": 0}
    assert body.read() == b""


def check_status_and_pong(client):
    timestamp = struct.pack(">q", 123456789)
    client.sendall(b"\x01\x00\x09\x01" + timestamp)
    with client.makefile("rb") as stream:
        check_status(stream)
        packet_id, payload = read_packet(stream)
        assert packet_id == 1 and payload.read() == timestamp
        assert stream.read(1) == b"", "server kept the session open after pong"


def test_independent_sessions(executable):
    with running_server(executable) as port, connect(port) as stalled:
        first_handshake = handshake(port)
        stalled.sendall(first_handshake[:4])

        with connect(port) as second:
            second.sendall(handshake(port))
            check_status_and_pong(second)

        stalled.sendall(first_handshake[4:])
        check_status_and_pong(stalled)


def test_capacity_and_timeout(executable):
    with running_server(executable) as port, contextlib.ExitStack() as stack:
        active = []
        for _ in range(8):
            client = stack.enter_context(connect(port))
            client.sendall(handshake(port) + b"\x01\x00")
            with client.makefile("rb") as stream:
                check_status(stream)
            # The status reply confirms this worker is waiting for ping.
            active.append(client)

        with connect(port) as overflow:
            try:
                assert overflow.recv(1) == b"", "ninth session was not closed"
            except ConnectionResetError:
                pass

        for client in active:
            client.settimeout(8)
            assert client.recv(1) == b"", "idle session was not closed"

        with connect(port) as recovered:
            recovered.sendall(handshake(port))
            check_status_and_pong(recovered)


LOGIN_UUID = bytes(range(16))
LOGIN_START = frame(0x00, b"\x06Tester" + LOGIN_UUID)


def start_configuration(client, stream, port):
    client.sendall(handshake(port, next_state=2) + LOGIN_START)
    packet_id, body = read_packet(stream)
    assert packet_id == 0x02
    assert read_exact(body, 16) == LOGIN_UUID
    assert read_string(body) == "Tester"
    assert read_var_int(body) == 0, "offline login should send no profile properties"
    assert body.read() == b"\x01", "protocol 767 includes the strict error handling flag"

    client.sendall(frame(0x03))
    packet_id, body = read_packet(stream)
    assert packet_id == 0x0C and read_var_int(body) == 1
    assert read_string(body) == "minecraft:vanilla" and body.read() == b""
    packet_id, body = read_packet(stream)
    assert packet_id == 0x0E
    assert read_var_int(body) == 1
    assert tuple(read_string(body) for _ in range(3)) == ("minecraft", "core", "1.21.1")
    assert body.read() == b""


CORE_PACK_REPLY = frame(0x07, b"\x01\x09minecraft\x04core\x061.21.1")


def check_world_registries(stream):
    registries = {}
    for _ in range(5):
        body = expect_packet(stream, 0x07)
        registry_id = read_string(body)
        entries = []
        for _ in range(read_var_int(body)):
            entries.append(read_string(body))
            assert read_exact(body, 1) == b"\x00", "expected data from the known core pack"
        assert body.read() == b""
        registries[registry_id] = entries

    assert registries["minecraft:dimension_type"] == ["minecraft:overworld"]
    assert registries["minecraft:worldgen/biome"] == ["minecraft:plains", "minecraft:taiga"]
    assert registries["minecraft:wolf_variant"] == ["minecraft:pale"]
    assert registries["minecraft:painting_variant"] == ["minecraft:kebab"]
    assert len(registries["minecraft:damage_type"]) == 24
    assert "minecraft:generic" in registries["minecraft:damage_type"]


def check_play_login(stream):
    body = expect_packet(stream, 0x2B)
    assert struct.unpack(">i", read_exact(body, 4))[0] == 1
    assert read_exact(body, 1) == b"\x00"  # Hardcore
    assert read_var_int(body) == 1
    assert read_string(body) == "cpp_server:flat_survival"
    assert tuple(read_var_int(body) for _ in range(3)) == (20, 2, 2)
    assert read_exact(body, 3) == b"\x00\x01\x00"
    assert read_var_int(body) == 0  # Overworld type in the synchronized registry
    assert read_string(body) == "cpp_server:flat_survival"
    assert body.read() == struct.pack(">qBBBBBBB", 0, 0, 255, 0, 1, 0, 0, 0)


def check_flat_chunk(stream):
    body = expect_packet(stream, 0x27)
    assert struct.unpack(">ii", read_exact(body, 8)) == (0, 0)
    assert read_exact(body, 1) == b"\x0a"  # Network NBT compound
    for expected_name in (b"MOTION_BLOCKING", b"WORLD_SURFACE"):
        assert read_exact(body, 1) == b"\x0c"  # NBT long array
        name_length = struct.unpack(">H", read_exact(body, 2))[0]
        assert read_exact(body, name_length) == expected_name
        array_length = struct.unpack(">i", read_exact(body, 4))[0]
        assert array_length == 37
        heights = [
            (word >> shift) & 0x1FF
            for (word,) in struct.iter_unpack(">Q", read_exact(body, 8 * array_length))
            for shift in range(0, 63, 9)
        ]
        assert heights[:256] == [4] * 256
    assert read_exact(body, 1) == b"\x00"

    sections = io.BytesIO(read_exact(body, read_var_int(body)))
    for index in range(24):
        count = struct.unpack(">H", read_exact(sections, 2))[0]
        if index == 0:
            assert count == 1024 and read_exact(sections, 1) == b"\x04"
            palette = [read_var_int(sections) for _ in range(read_var_int(sections))]
            assert palette == [0, 79, 10, 9]
            assert read_var_int(sections) == 256
            states = [
                palette[(word >> shift) & 0xF]
                for (word,) in struct.iter_unpack(">Q", read_exact(sections, 2048))
                for shift in range(0, 64, 4)
            ]
            assert states == [79] * 256 + [10] * (2 * 256) + [9] * 256 + [0] * (12 * 256)
        else:
            assert count == 0 and read_exact(sections, 3) == b"\x00\x00\x00"
        assert read_exact(sections, 3) == b"\x00\x00\x00"  # Singleton plains biome
    assert sections.read() == b"" and read_var_int(body) == 0  # Block entities

    masks = [
        [struct.unpack(">Q", read_exact(body, 8))[0] for _ in range(read_var_int(body))]
        for _ in range(4)
    ]
    all_sections = (1 << 26) - 1
    assert masks == [[all_sections ^ 1], [], [1], [all_sections]]
    assert read_var_int(body) == 25
    for section in range(25):
        assert read_var_int(body) == 2048
        dark_bytes = 512 if section == 0 else 0
        assert read_exact(body, 2048) == bytes(dark_bytes) + b"\xff" * (2048 - dark_bytes)
    assert read_var_int(body) == 0 and body.read() == b""


def check_world_entry(client, stream):
    check_play_login(stream)
    assert expect_packet(stream, 0x5D).read() == struct.pack(">fBf", 20, 20, 5)
    assert expect_packet(stream, 0x54).read() == b"\x00\x00"
    assert expect_packet(stream, 0x56).read() == struct.pack(">Qf", (8 << 38) | (8 << 12) | (-60 & 0xFFF), 0)
    spawn = expect_packet(stream, 0x40)
    assert struct.unpack(">dddffB", read_exact(spawn, 33)) == (8.5, -60.0, 8.5, 0.0, 0.0, 0)
    teleport_id = read_var_int(spawn)
    assert teleport_id == 1 and spawn.read() == b""
    client.sendall(frame(0x00, bytes([teleport_id])))
    assert expect_packet(stream, 0x22).read() == struct.pack(">Bf", 13, 0)
    assert expect_packet(stream, 0x0D).read() == b""
    check_flat_chunk(stream)
    assert expect_packet(stream, 0x0C).read() == b"\x01"


CHUNK_BATCH_RECEIVED = frame(0x08, struct.pack(">f", 8))


def read_chunk_batch(stream):
    assert expect_packet(stream, 0x0D).read() == b""
    coordinates = []
    while True:
        packet_id, body = read_packet(stream)
        if packet_id == 0x0C:
            assert read_var_int(body) == len(coordinates) and body.read() == b""
            assert 1 <= len(coordinates) <= 8
            return coordinates
        assert packet_id == 0x27
        coordinates.append(struct.unpack(">ii", read_exact(body, 8)))


def expect_chunk_center(stream, x, z):
    body = expect_packet(stream, 0x54)
    assert (read_var_int(body), read_var_int(body)) == (x, z) and body.read() == b""


def read_forgotten_chunk(stream):
    z, x = struct.unpack(">ii", expect_packet(stream, 0x21).read())
    return x, z


def check_chunk_streaming(client, stream):
    # The spawn chunk is already present. Acknowledge each batch to fill the view.
    loaded = {(0, 0)}
    for _ in range(3):
        client.sendall(CHUNK_BATCH_RECEIVED)
        batch = read_chunk_batch(stream)
        assert len(batch) == 8 and len(loaded.union(batch)) == len(loaded) + len(batch)
        loaded.update(batch)
    assert loaded == {(x, z) for x in range(-2, 3) for z in range(-2, 3)}
    client.sendall(CHUNK_BATCH_RECEIVED)

    # Looking, jumping in place and then crossing west of 0 should shift only the X edge.
    client.sendall(
        frame(0x1C, struct.pack(">ff?", 90, 10, True))
        + frame(0x1D, b"\x00")
        + frame(0x1A, struct.pack(">ddd?", 8.5, -59.5, 8.5, False))
        + frame(0x1B, struct.pack(">dddff?", -0.5, -60.0, 8.5, 90, 10, True))
    )
    assert {read_forgotten_chunk(stream) for _ in range(5)} == {(2, z) for z in range(-2, 3)}
    expect_chunk_center(stream, -1, 0)
    entered = read_chunk_batch(stream)
    assert len(entered) == 5 and set(entered) == {(-3, z) for z in range(-2, 3)}

    # Now cross a Z boundary and check that only the new row is sent.
    client.sendall(CHUNK_BATCH_RECEIVED + frame(0x1A, struct.pack(">ddd?", -0.5, -60, 16, True)))
    assert {read_forgotten_chunk(stream) for _ in range(5)} == {(x, -2) for x in range(-3, 2)}
    expect_chunk_center(stream, -1, 1)
    entered = read_chunk_batch(stream)
    assert len(entered) == 5 and set(entered) == {(x, 3) for x in range(-3, 2)}
    client.sendall(CHUNK_BATCH_RECEIVED)


def check_keep_alives(client, stream):
    client.settimeout(12)
    first = expect_packet(stream, 0x26).read()
    assert first == struct.pack(">q", 1)
    client.sendall(frame(0x18, first))
    second = expect_packet(stream, 0x26).read()
    assert second == struct.pack(">q", 2)
    client.sendall(frame(0x18, second))


def test_login_and_configuration(executable):
    with running_server(executable) as port:
        with connect(port) as client, client.makefile("rb") as stream:
            start_configuration(client, stream, port)
            client.sendall(
                frame(0x02, b"\x0fminecraft:brand\x07vanilla")
                + frame(0x00, b"\x05en_us\x08\x00\x01\x7f\x01\x00\x01")
                + CORE_PACK_REPLY
            )
            check_world_registries(stream)
            packet_id, body = read_packet(stream)
            assert packet_id == 0x03 and body.read() == b""

            client.sendall(frame(0x03))
            check_world_entry(client, stream)
            check_chunk_streaming(client, stream)
            check_keep_alives(client, stream)
            client.sendall(frame(0x1A, struct.pack(">ddd?", float("nan"), -60, 16, True)))
            assert stream.read(1) == b"", "server accepted nonfinite movement"

        with connect(port) as client, client.makefile("rb") as stream:
            start_configuration(client, stream, port)
            client.sendall(frame(0x07, b"\x00"))
            body = expect_packet(stream, 0x02)
            assert read_exact(body, 1) == b"\x08"
            reason_length = struct.unpack(">H", read_exact(body, 2))[0]
            assert b"built-in core pack" in read_exact(body, reason_length)
            assert body.read() == b"" and stream.read(1) == b""

        with connect(port) as client, client.makefile("rb") as stream:
            client.sendall(handshake(port, next_state=2, version_low_byte=0xFE))
            packet_id, body = read_packet(stream)
            assert packet_id == 0x00 and "1.21.1" in json.loads(read_string(body))["text"]
            assert stream.read(1) == b""

        with connect(port) as client:
            # Login Start with a truncated UUID.
            client.sendall(handshake(port, next_state=2) + frame(0x00, b"\x06Tester" + LOGIN_UUID[:-1]))
            assert client.recv(1) == b""

        with connect(port) as client, client.makefile("rb") as stream:
            start_configuration(client, stream, port)
            client.sendall(frame(0x03))  # Too early. The Known Packs reply must come first.
            assert stream.read(1) == b""


if __name__ == "__main__":
    test_independent_sessions(sys.argv[1])
    test_capacity_and_timeout(sys.argv[1])
    test_login_and_configuration(sys.argv[1])
    print("Concurrent sessions, login, configuration, chunk streaming, movement, and keep-alive passed")
