"""Exercise status, login, and concurrent sessions over loopback TCP."""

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
    assert packet_id == 0x0E and body.read() == b"\x00"


def test_login_and_configuration(executable):
    with running_server(executable) as port:
        with connect(port) as client, client.makefile("rb") as stream:
            start_configuration(client, stream, port)
            client.sendall(
                frame(0x02, b"\x0fminecraft:brand\x07vanilla")
                + frame(0x00, b"\x05en_us\x08\x00\x01\x7f\x01\x00\x01")
                + frame(0x07, b"\x00")
            )
            packet_id, body = read_packet(stream)
            assert packet_id == 0x03 and body.read() == b""

            client.sendall(frame(0x03))
            packet_id, body = read_packet(stream)
            assert packet_id == 0x1D and read_exact(body, 1) == b"\x08"
            reason_length = struct.unpack(">H", read_exact(body, 2))[0]
            assert read_exact(body, reason_length).startswith(b"Login and configuration complete.")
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
    print("Concurrent sessions, capacity, idle timeout, login, and configuration passed")
