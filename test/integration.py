"""Exercise the actual Linux server, including cross-reactor requests and shutdown."""
import concurrent.futures
import http.client
import json
from pathlib import Path
import signal
import socket
import subprocess
import sys
import time


def api(connection, method, path, body=None, status=200):
    data = json.dumps(body) if body is not None else None
    connection.request(method, path, data, {"Content-Type": "application/json"})
    response = connection.getresponse()
    content = response.read()
    assert response.status == status, (method, path, response.status, content)
    if status == 204:
        assert not content and response.getheader("Content-Length") is None
        return
    assert response.getheader("Content-Type") == "application/json"
    return json.loads(content)


def test(port, threads, stop):
    address = ("127.0.0.1", port)
    server = subprocess.Popen([sys.argv[1], "--port", str(port), "--threads", str(threads)],
                              stdout=subprocess.PIPE)
    try:
        assert b"listening" in server.stdout.readline()
        slow = socket.create_connection(address, timeout=5)
        slow.sendall(b"GET /health HTTP/1.1\r\nHost: test\r\n")
        conn = http.client.HTTPConnection(*address, timeout=5)
        assert api(conn, "GET", "/health") == {"status": "ok"}
        sock = conn.sock
        api(conn, "GET", "/missing", status=404)
        api(conn, "DELETE", "/health", status=405)
        api(conn, "POST", "/items", {"name": 1}, 400)
        for i in range(1, 21):
            item = api(conn, "POST", "/items", {"name": "я" * 5000, "value": i}, 201)
            assert item["id"] == i and item["version"] == 1
        assert conn.sock is sock
        assert [x["id"] for x in api(conn, "GET", "/items?limit=4&offset=8")] == [9, 10, 11, 12]
        assert api(conn, "GET", "/items?limit=0") == []
        assert api(conn, "PUT", "/items/1", {"version": 1, "name": "b", "value": 3})["version"] == 2
        api(conn, "PUT", "/items/1", {"version": 1, "name": "c", "value": 0}, 409)
        api(conn, "PATCH", "/items/1", {"version": 1, "value": 0}, 409)
        assert api(conn, "PATCH", "/items/1", {"version": 2, "value": 8})["name"] == "b"

        with socket.create_connection(address, timeout=5) as stream:
            stream.sendall(b"POST /items/1/increment HTTP/1.1\r\nHost: test\r\n"
                           b"Content-Length: 11\r\nContent-Type: application/json\r\n\r\n" + b'{"del')
            time.sleep(0.01)
            stream.sendall(b'ta":1}' + b"GET /items/1 HTTP/1.1\r\nHost: test\r\n\r\n"
                           b"GET /health HTTP/1.1\r\nHost: test\r\nConnection: Close\r\n\r\n")
            raw = stream.makefile("rb")
            for expected in [9, 9, "ok"]:
                assert raw.readline().startswith(b"HTTP/1.1 200")
                headers = http.client.parse_headers(raw)
                obj = json.loads(raw.read(int(headers["Content-Length"])))
                assert obj.get("value", obj.get("status")) == expected
            assert raw.read() == b""
            raw.close()

        def compete(i):
            c = http.client.HTTPConnection(*address, timeout=5)
            method = "DELETE" if i % 4 == 0 else "GET"
            c.request(method, "/items/2")
            r = c.getresponse()
            r.read()
            c.close()
            assert r.status in ([204, 404] if method == "DELETE" else [200, 404])
            return r.status

        with concurrent.futures.ThreadPoolExecutor(12) as pool:
            assert list(pool.map(compete, range(64))).count(204) == 1
        api(conn, "GET", "/items/2", status=404)
        api(conn, "DELETE", "/items/1", status=204)
        assert [x["id"] for x in api(conn, "GET", "/items")] == list(range(3, 21))
        with socket.create_connection(address, timeout=5) as bad:
            bad.sendall(b"broken\r\n\r\n")
            assert bad.recv(1024).startswith(b"HTTP/1.1 400")
        if threads > 1:
            subprocess.run([sys.executable, str(Path(__file__).with_name("race.py")),
                            "--port", str(port), "--clients", "32", "--count", "25"], check=True)
        # Force a partial send. A slow reader must not hold up other clients.
        reader = http.client.HTTPConnection(*address, timeout=8)
        reader.connect()
        reader.sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 65536)
        for _ in range(5):
            api(conn, "POST", "/items", {"name": "a" * 800000, "value": 0}, 201)
        reader.request("GET", "/items")
        pending = reader.getresponse()
        assert pending.status == 200 and int(pending.getheader("Content-Length")) > 4000000
        assert api(conn, "GET", "/health")["status"] == "ok"
        server.send_signal(stop)
        time.sleep(0.05)
        slow.sendall(b"\r\n")
        assert slow.recv(4096).startswith(b"HTTP/1.1 200")
        slow.close()
        assert len(json.loads(pending.read())[-1]["name"]) == 800000
        reader.close()
        assert server.wait(timeout=7) == 0
        conn.close()
    finally:
        if server.poll() is None:
            server.kill()
            server.wait()


with socket.socket() as probe:
    probe.bind(("127.0.0.1", 0))
    port = probe.getsockname()[1]
test(port, 1, signal.SIGINT)
test(port, 4, signal.SIGTERM)
