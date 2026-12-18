import argparse
import csv
import http.client
import itertools
import json
import os
from pathlib import Path
import resource
import socket
import subprocess
import sys
import time


def measure(profile, threads, clients, seconds):
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
    server = subprocess.Popen(
        ["build/server", "--port", str(port), "--threads", str(threads)],
        stdout=subprocess.PIPE, text=True)
    control = http.client.HTTPConnection("127.0.0.1", port, timeout=15)
    try:
        if "listening" not in server.stdout.readline():
            raise RuntimeError("server failed to start")
        if profile != "A":
            for i in range(100):
                control.request("POST", "/items", '{"name":"load","value":0}',
                                {"Content-Type": "application/json"})
                result = control.getresponse()
                if result.status != 201 or json.loads(result.read())["id"] != i + 1:
                    raise RuntimeError("cannot seed storage")

        cmd = ["wrk", "-t4", f"-c{clients}", f"-d{seconds}s", "--timeout", "2s",
               "-s", "bench/load.lua", f"http://127.0.0.1:{port}"]
        raw = subprocess.check_output(cmd, env=dict(os.environ, PROFILE=profile),
                                      text=True, timeout=seconds + 45)
        data = next(line.split(",")[1:] for line in raw.splitlines() if line.startswith("DATA,"))
        if int(data[0]) == 0:
            raise RuntimeError(raw)
        peak = next(line.split()[1] for line in Path(f"/proc/{server.pid}/status")
                    .read_text().splitlines() if line.startswith("VmHWM:"))
        hot = ""
        if profile == "D":
            time.sleep(.2)
            control.request("GET", "/items/1")
            hot = json.loads(control.getresponse().read())["value"]
        return [profile, threads, clients, seconds, *data, peak, hot]
    finally:
        control.close()
        server.terminate()
        try:
            if server.wait(12) != 0:
                raise RuntimeError("server failed during benchmark")
        except subprocess.TimeoutExpired:
            server.kill()
            server.wait()
            raise


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--seconds", type=int, default=60)
    parser.add_argument("--threads", type=int, nargs="+", default=[len(os.sched_getaffinity(0))])
    parser.add_argument("--clients", type=int, nargs="+", default=[100, 1000, 10000])
    parser.add_argument("--profiles", default="ABCDE")
    args = parser.parse_args()
    if any(p not in "ABCDE" for p in args.profiles) or not args.profiles:
        parser.error("profiles must be a subset of ABCDE")
    if min([args.seconds, *args.threads, *args.clients]) < 1 or any(c % 4 for c in args.clients):
        parser.error("positive arguments required, clients must be divisible by 4")
    if resource.getrlimit(resource.RLIMIT_NOFILE)[0] < max(args.clients) + 4 * max(args.threads) + 32:
        parser.error("raise ulimit -n in the shell before starting the benchmark")
    out = csv.writer(sys.stdout, lineterminator="\n")
    out.writerow("profile threads clients seconds requests elapsed_s rps p50_us p99_us p999_us connect read write timeout status peak_kib hot_value".split())
    for profile, n, c in itertools.product(args.profiles, args.threads, args.clients):
        print(profile, n, c, file=sys.stderr, flush=True)
        out.writerow(measure(profile, n, c, args.seconds))
        sys.stdout.flush()


if __name__ == "__main__":
    main()
