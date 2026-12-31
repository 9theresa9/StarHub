"""Compare verified replay and authenticated TCP transactions on the same runner."""
import argparse
import os
from pathlib import Path
import statistics
import subprocess
import sys
import tempfile
import time

import host
from test_ethernet import connect, hello, port, request, snapshot


def replay(program, script, expected_tx):
    start = time.perf_counter()
    result = subprocess.run([program], input=script, capture_output=True,
                            env=host.env, check=True, timeout=15)
    elapsed = time.perf_counter() - start
    assert not result.stderr and b"rx=300000 " in result.stdout
    assert result.stdout.count(b"TX B 125#FF00\n") == expected_tx
    assert result.stdout.count(b"\nTX ") == expected_tx
    # Only the final status line may have extra zero-valued acquisition counters.
    output = result.stdout
    suffix = b" observed=0 decode_errors=0\n"
    if output.endswith(suffix):
        output = output[:-len(suffix)] + b"\n"
    return 300000 / elapsed, output


def someip(program, width=1):
    host.binary = program
    number = port()
    with host.service(NCU_SOMEIP_PORT=number, NCU_SECOC_KEY_FILE=str(secret)) as peer, connect(number) as sock:
        nonce = hello(sock)
        count = 2048
        packets = [request(key, nonce, i % 256, i + 1) for i in range(count + 1)]
        batches = [b"".join(packets[i:i + width]) for i in range(1, count + 1, width)]
        sock.sendall(packets[0])
        snapshot(sock, key, nonce, 0, 1)
        start = time.perf_counter()
        data = []
        for batch in batches:
            sock.sendall(batch)
            for _ in range(width):
                i = len(data) + 1
                data.append(snapshot(sock, key, nonce, i % 256, i + 1))
        elapsed = time.perf_counter() - start
        assert f"served={count + 1} " in host.send(peer, "ETH")
        return count / elapsed, data


def pipeline(program):
    return someip(program, 32)


def compare(name, workload, *args):
    samples = {program: [] for program in programs}
    for trial in range(5):
        results = []
        for program in programs[::1 if trial % 2 == 0 else -1]:
            rate, output = workload(program, *args)
            samples[program].append(rate)
            results.append(output)
        assert results[0] == results[1], name
    old, new = [statistics.median(samples[p]) for p in programs]
    if new < old * 0.8:
        print(f"::warning::{name} throughput below 80% of parent", file=sys.stderr)
    print(f"{name} | {old:.1f} | {new:.1f} | {new / old:.2f}x", flush=True)


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("programs", nargs=2, metavar="TBOX")
parser.add_argument("--replay-only", action="store_true", help="Skip network workloads")
options = parser.parse_args()
programs = options.programs
print("Workload | Parent/s | Current/s | Ratio")
print("--- | ---: | ---: | ---:")
forward = b"CAN A 125#FF00\n"
filtered = b"CAN B 123#0102\nCAN A 124#0102\n"
compare("replay", replay, (forward + filtered) * 100000 + b"STATUS\n", 100000)
compare("replay_tx", replay, forward * 300000 + b"STATUS\n", 300000)
compare("replay_filter", replay, filtered * 150000 + b"STATUS\n", 0)
if options.replay_only:
    sys.exit(0)
with tempfile.TemporaryDirectory() as tmp:
    key = os.urandom(32)
    secret = Path(tmp) / "key"
    secret.write_bytes(key)
    secret.chmod(0o600)
    compare("someip", someip)
    compare("pipeline", pipeline)
