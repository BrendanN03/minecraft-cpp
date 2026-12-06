"""Exercise concurrent sessions against the built server over loopback TCP."""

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


def handshake(port):
    # Protocol 767, localhost, the selected port, and next state Status.
    return b"\x10\x00\xff\x05\x09localhost" + struct.pack(">H", port) + b"\x01"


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


if __name__ == "__main__":
    test_independent_sessions(sys.argv[1])
    test_capacity_and_timeout(sys.argv[1])
    print("Concurrent sessions, capacity, and idle timeout passed")
