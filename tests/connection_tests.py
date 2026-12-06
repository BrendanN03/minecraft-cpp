"""Exercise status, login, static world entry, and concurrent sessions over loopback TCP."""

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
            return result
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
        expected_heights = [4] * 256
        expected_heights[11 * 16 + 8] = 5
        assert heights[:256] == expected_heights
    assert read_exact(body, 1) == b"\x00"

    sections = io.BytesIO(read_exact(body, read_var_int(body)))
    for index in range(24):
        count = struct.unpack(">H", read_exact(sections, 2))[0]
        if index == 0:
            assert count == 1025 and read_exact(sections, 1) == b"\x04"
            palette = [read_var_int(sections) for _ in range(read_var_int(sections))]
            assert palette == [0, 79, 10, 9]
            assert read_var_int(sections) == 256
            states = [
                palette[(word >> shift) & 0xF]
                for (word,) in struct.iter_unpack(">Q", read_exact(sections, 2048))
                for shift in range(0, 64, 4)
            ]
            expected = [79] * 256 + [10] * (2 * 256) + [9] * 256 + [0] * (12 * 256)
            expected[4 * 256 + 11 * 16 + 8] = 10
            assert states == expected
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
        expected = bytearray(bytes(dark_bytes) + b"\xff" * (2048 - dark_bytes))
        if section == 0:
            expected[(4 * 256 + 11 * 16 + 8) // 2] = 0xF0
        assert read_exact(body, 2048) == expected
    assert read_var_int(body) == 0 and body.read() == b""


def check_world_entry(client, stream):
    check_play_login(stream)
    assert expect_packet(stream, 0x5D).read() == struct.pack(">fBf", 20, 20, 5)
    assert expect_packet(stream, 0x54).read() == b"\x00\x00"
    border = expect_packet(stream, 0x25)
    assert struct.unpack(">dddd", read_exact(border, 32)) == (8, 8, 16, 16)
    assert tuple(read_var_int(border) for _ in range(4)) == (0, 29_999_984, 0, 0)
    assert border.read() == b""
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
    client.sendall(
        frame(0x08, struct.pack(">f", 8))
        + frame(0x1B, struct.pack(">dddff?", 15.5, -60, 8.5, 90, 10, True))
        + frame(0x1A, struct.pack(">ddd?", 16.5, -60, 8.5, True))
    )
    objective = expect_packet(stream, 0x5E)
    assert read_string(objective) == "mining_tycoon"
    assert objective.read() == b"\x00\x08\x00\x0dMining Tycoon\x00\x00"
    check_wallet(stream, 0, "Dirt", 1)
    display = expect_packet(stream, 0x57)
    assert read_var_int(display) == 1 and read_string(display) == "mining_tycoon"
    assert display.read() == b""
    check_system_chat(stream, "Mine the raised Dirt block. Right-click it to upgrade.")


MINE = (8 << 38) | (11 << 12) | (-60 & 0xFFF)


def check_system_chat(stream, message):
    body = expect_packet(stream, 0x6C)
    assert read_exact(body, 1) == b"\x08"  # NBT TAG_String
    length = struct.unpack(">H", read_exact(body, 2))[0]
    assert read_exact(body, length).decode() == message
    assert body.read() == b"\x00", "expected chat, without the action-bar overlay"


def check_wallet(stream, balance, material, payout):
    body = expect_packet(stream, 0x61)
    assert read_string(body) == "mining_balance" and read_string(body) == "mining_tycoon"
    assert read_var_int(body) == balance
    for prefix, label in ((b"\x01", f"{material} (+${payout})"), (b"\x01\x02", f"${balance}")):
        assert read_exact(body, len(prefix) + 1) == prefix + b"\x08"
        length = struct.unpack(">H", read_exact(body, 2))[0]
        assert read_exact(body, length).decode() == label
    assert body.read() == b""


def check_block_update(stream, position, state):
    body = expect_packet(stream, 0x09)
    assert struct.unpack(">Q", read_exact(body, 8))[0] == position
    assert read_var_int(body) == state and body.read() == b""


def check_tycoon(client, stream):
    sequence = 0

    def dig(action, position=MINE):
        nonlocal sequence
        sequence += 1
        client.sendall(frame(0x24, struct.pack(">BQBB", action, position, 1, sequence)))
        return sequence

    def use():
        nonlocal sequence
        sequence += 1
        client.sendall(frame(0x38, struct.pack(">BQBfff?B", 0, MINE, 1, 0.5, 1, 0.5, False, sequence)))
        return sequence

    def ack(expected):
        assert expect_packet(stream, 0x05).read() == bytes([expected])

    def finish_break(balance, material, state, payout):
        finished = dig(2)
        check_block_update(stream, MINE, state)
        ack(finished)
        check_wallet(stream, balance, material, payout)
        return finished

    # The outside-border report was discarded, so this start is still out of reach.
    ack(dig(0))
    finished = dig(2)
    check_block_update(stream, MINE, 10)
    ack(finished)
    client.sendall(frame(0x1A, struct.pack(">ddd?", 8.5, -60, 8.5, True)))

    # Cancelled breaks and ordinary terrain never pay.
    ack(dig(0))
    dig(1)
    finished = dig(2)
    check_block_update(stream, MINE, 10)
    ack(finished)
    grass = (8 << 38) | (9 << 12) | (-61 & 0xFFF)
    ack(dig(0, grass))
    finished = dig(2, grass)
    check_block_update(stream, grass, 9)
    ack(finished)

    ack(use())
    check_system_chat(stream, "Clay costs $10.")
    ack(dig(0))
    first_finish = finish_break(1, "Dirt", 10, 1)
    # Holding left click can send consecutive finishes for the same target.
    # Replaying a finish with the same sequence must not pay a second time.
    client.sendall(frame(0x24, struct.pack(">BQBB", 2, MINE, 1, first_finish)))
    finish_break(2, "Dirt", 10, 1)

    # Cancel the active target after a successful series. A finish can only pay
    # once the player starts targeting the mining block again.
    dig(1)
    finished = dig(2)
    check_block_update(stream, MINE, 10)
    ack(finished)
    ack(dig(0))
    for balance in range(3, 11):
        finish_break(balance, "Dirt", 10, 1)
    bought = use()
    check_block_update(stream, MINE, 5798)
    ack(bought)
    check_wallet(stream, 0, "Clay", 3)
    check_system_chat(stream, "Clay unlocked!")
    # The upgraded block occupies the same target, so continued finishes pay at the new rate.
    for balance in range(3, 31, 3):
        finish_break(balance, "Clay", 5798, 3)
    bought = use()
    check_block_update(stream, MINE, 2047)
    ack(bought)
    check_wallet(stream, 0, "Wool", 8)
    check_system_chat(stream, "Wool unlocked!")
    ack(dig(0))
    finish_break(8, "Wool", 2047, 8)
    ack(use())
    check_system_chat(stream, "You reached the final block tier.")


def check_keep_alives(client, stream):

    # Moving, even past the border in this synthetic client, sends no new chunks.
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
            check_tycoon(client, stream)
            check_keep_alives(client, stream)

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
    print("Concurrent sessions, login, bordered world entry, mining, progression, and keep-alive passed")
