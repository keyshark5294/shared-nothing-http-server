import http.client
import json
import signal
import socket
import subprocess
import sys
import time
from contextlib import ExitStack


HEALTH = b"GET /health HTTP/1.1\r\nHost: localhost\r\n\r\n"
INCREMENT = (b"POST /items/1/increment HTTP/1.1\r\nHost: localhost\r\n"
             b"Content-Type: application/json\r\nContent-Length: 11\r\n\r\n"
             b'{"delta":1}')


def read_response(stream, expected=200):
    line = stream.readline()
    if not line.startswith(f"HTTP/1.1 {expected} ".encode()):
        raise RuntimeError(f"unexpected response {line!r}")
    headers = http.client.parse_headers(stream)
    return json.loads(stream.read(int(headers["Content-Length"])))


def test_shutdown(binary, threads, stop):
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        address = probe.getsockname()
    with ExitStack() as stack:
        def connect():
            sock = stack.enter_context(socket.create_connection(address, timeout=8))
            return sock, stack.enter_context(sock.makefile("rb"))

        server = stack.enter_context(subprocess.Popen(
            [binary, "--port", str(address[1]), "--threads", str(threads)],
            stdout=subprocess.PIPE))
        stack.callback(server.kill)
        if b"listening" not in server.stdout.readline():
            raise RuntimeError("no startup message")

        control, stream = connect()
        body = b'{"name":"shutdown","value":0}'
        control.sendall(b"POST /items HTTP/1.1\r\nHost: localhost\r\n"
                        b"Content-Type: application/json\r\n"
                        + f"Content-Length: {len(body)}\r\n\r\n".encode() + body)
        assert read_response(stream, 201)["id"] == 1
        control.sendall(HEALTH * 65)
        for _ in range(65):
            assert read_response(stream) == {"status": "ok"}

        clients = [connect() for _ in range(48)]
        for sock, reader in clients:
            sock.sendall(HEALTH + INCREMENT[:-1])
            assert read_response(reader) == {"status": "ok"}

        server.send_signal(stop)
        assert stream.read(1) == b""
        deadline = time.monotonic() + 2
        while True:
            try:
                with socket.create_connection(address, timeout=1):
                    pass
            except ConnectionRefusedError:
                break
            except ConnectionResetError:
                pass
            if time.monotonic() >= deadline:
                raise RuntimeError("listener still active")
            time.sleep(.01)

        for sock, _ in clients:
            sock.sendall(INCREMENT[-1:])
        replies = [read_response(reader) for _, reader in clients]
        assert sorted(obj["value"] for obj in replies) == list(range(1, len(clients) + 1))
        assert all(obj["version"] == obj["value"] + 1 for obj in replies)
        assert all(reader.read(1) == b"" for _, reader in clients)
        assert server.wait(8) == 0


if __name__ == "__main__":
    test_shutdown(sys.argv[1], 1, signal.SIGINT)
    test_shutdown(sys.argv[1], 8, signal.SIGTERM)
