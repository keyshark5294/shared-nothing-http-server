"""Run isolated local wrk scenarios and print CSV to stdout."""
import argparse
import http.client
import json
import os
from pathlib import Path
import subprocess
import sys


def run(profile, threads, clients, args):
    url = f"http://127.0.0.1:{args.port}"
    process = subprocess.Popen([args.server, "--threads", str(threads), "--port", str(args.port)],
                               stdout=subprocess.PIPE)
    try:
        if b"listening" not in process.stdout.readline():
            raise RuntimeError("server did not start")
        control = http.client.HTTPConnection("127.0.0.1", args.port, timeout=10)
        seeds = {"A": 0, "B": 1000, "C": 5000, "D": 1, "E": 5000}
        for _ in range(seeds[profile]):
            control.request("POST", "/items", '{"name":"seed","value":0}',
                            {"Content-Type": "application/json"})
            result = control.getresponse()
            result.read()
            if result.status != 201:
                raise RuntimeError("seeding failed")
        output = subprocess.check_output(
            [args.wrk, "-t4", f"-c{clients}", f"-d{args.seconds}s", "--timeout", "5s",
             "-s", str(Path(__file__).with_name("load.lua")), url],
            text=True, env=dict(os.environ, PROFILE=profile), timeout=args.seconds + 30)
        print(output, file=sys.stderr)
        line = next(line for line in output.splitlines() if line.startswith("RESULT "))
        _, count, rps, p50, p99, p999, errors = line.split()
        peak = "NA"
        for field in Path(f"/proc/{process.pid}/status").read_text().splitlines():
            if field.startswith("VmHWM:"):
                peak = field.split()[1]
        hot_value = ""
        if profile == "D":
            control.request("GET", "/items/1")
            hot_value = json.loads(control.getresponse().read())["value"]
        print(profile, threads, clients, args.seconds, count, rps, p50, p99, p999,
              errors, peak, hot_value, sep=",", flush=True)
        control.close()
    finally:
        process.terminate()
        if process.wait(timeout=10) != 0:
            raise RuntimeError("server failed")


parser = argparse.ArgumentParser()
parser.add_argument("--wrk", default="wrk")
parser.add_argument("--server", default="./build/server")
parser.add_argument("--profiles", default="ABCDE")
parser.add_argument("--threads", type=int, nargs="+", default=[8])
parser.add_argument("--clients", type=int, nargs="+", default=[100, 1000, 10000])
parser.add_argument("--seconds", type=int, default=60)
parser.add_argument("--port", type=int, default=18080)
args = parser.parse_args()
print("profile,threads,clients,seconds,requests,rps,p50_us,p99_us,p999_us,errors,peak_kib,hot_value")
for profile in args.profiles:
    for threads in args.threads:
        for clients in args.clients:
            run(profile, threads, clients, args)
