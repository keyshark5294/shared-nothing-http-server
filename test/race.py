"""Run against an already started server. Uses only Python's standard library."""
import argparse
import asyncio
import json


async def request(reader, writer, method, path, body=None, expected=200):
    data = b"" if body is None else json.dumps(body).encode()
    writer.write((
        f"{method} {path} HTTP/1.1\r\nHost: localhost\r\n"
        f"Content-Type: application/json\r\nContent-Length: {len(data)}\r\n\r\n"
    ).encode() + data)
    await writer.drain()
    headers = await reader.readuntil(b"\r\n\r\n")
    status = int(headers.split()[1])
    if status != expected:
        raise RuntimeError(f"{method} {path}: {status}, expected {expected}")
    fields = dict(line.split(b":", 1) for line in headers.lower().split(b"\r\n")[1:] if line)
    return json.loads(await reader.readexactly(int(fields[b"content-length"])))


async def run(args):
    control = await asyncio.open_connection(args.host, args.port)
    item = await request(*control, "POST", "/items", {"name": "hot", "value": 0}, 201)
    path = f"/items/{item['id']}"
    start = asyncio.Event()
    connections = []

    async def client(reader, writer):
        await start.wait()
        for _ in range(args.count):
            await request(reader, writer, "POST", path + "/increment", {"delta": 1})
        writer.close()
        await writer.wait_closed()

    try:
        # Open all sockets before sending the first increment.
        for _ in range(args.clients):
            connections.append(await asyncio.open_connection(args.host, args.port))
        tasks = [asyncio.create_task(client(*pair)) for pair in connections]
        start.set()
        await asyncio.gather(*tasks)
        result = await request(*control, "GET", path)
        expected = args.clients * args.count
        if result["value"] != expected or result["version"] != expected + 1:
            raise RuntimeError(f"lost updates: {result}, expected value={expected}")
        print(f"{args.clients} x {args.count}: {result}", flush=True)
    finally:
        for reader, writer in connections + [control]:
            writer.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=8080)
    parser.add_argument("--clients", type=int, default=1000)
    parser.add_argument("--count", type=int, default=100)
    args = parser.parse_args()
    asyncio.run(asyncio.wait_for(run(args), timeout=180))
