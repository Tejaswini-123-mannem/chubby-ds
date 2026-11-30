"""Run Chubby's correctness scenarios and record raw latency measurements."""

import argparse
import json
import math
from pathlib import Path
import platform
from statistics import median
import subprocess
import sys
from tempfile import TemporaryDirectory

from replica_demo import run


def summarize(samples):
    ordered = sorted(samples)
    return {
        "samples": len(ordered),
        "median_ms": median(ordered),
        "p95_ms": ordered[math.ceil(0.95 * len(ordered)) - 1],
    }


def exercise(build, base):
    scenarios = {
        "lock": [build / "lock_demo"],
        "sessions": [build / "session_demo"],
    }
    with TemporaryDirectory(prefix="chubby-fencing-") as directory:
        scenarios["fencing"] = [build / "fencing_demo", directory]
        demo = Path(__file__).with_name("replica_demo.py")
        for name, arguments in {
            "crash_restart_quorum": [],
            "leases": ["--leases"],
            "files": ["--files"],
            "partition": ["--partition"],
            "paused_writer": ["--fencing-writer", build / "resource_write"],
        }.items():
            scenarios[name] = [sys.executable, demo, build / "chubby_replica",
                               "--base-port", str(base), *arguments]
        results = {}
        for name, argv in scenarios.items():
            result = subprocess.run(argv, text=True, capture_output=True, timeout=60)
            if result.returncode != 0:
                raise RuntimeError(f"{name} failed\n{result.stdout}{result.stderr}")
            results[name] = result.stdout.splitlines()
            print(f"Passed {name}", flush=True)
    return results


def measure(build, base, iterations, contending_clients, failovers):
    replica = build / "chubby_replica"
    executable = build / "lock_workload"
    acquisitions = {}
    for name, clients in (("uncontended", 1), ("contended", contending_clients)):
        with TemporaryDirectory(prefix="chubby-workload-") as directory:
            workers = run(replica, base, Path(directory), workload=(executable, clients, iterations))
        samples = [sample for worker in workers for sample in worker["acquisitions"]]
        if sorted(sample["token"] for sample in samples) != list(range(1, len(samples) + 1)):
            raise AssertionError(f"{name} returned duplicate or missing fencing tokens")
        acquisitions[name] = {
            "clients": clients,
            "acquisitions_per_client": iterations,
            "busy_responses": sum(worker["busy_responses"] for worker in workers),
            **summarize([sample["ms"] for sample in samples]),
            "workers": workers,
        }
        print(f"Measured {name} acquisitions", flush=True)

    trials = []
    for trial in range(failovers):
        with TemporaryDirectory(prefix="chubby-failover-") as directory:
            trials.append(run(replica, base, Path(directory), failover=True))
        print(f"Measured failover {trial + 1}/{failovers}", flush=True)
    return {
        "acquisition": acquisitions,
        "failover": {**summarize([trial["ms"] for trial in trials]), "trials": trials},
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build_directory", type=Path)
    parser.add_argument("--output", type=Path, default=Path("evaluation_results.json"))
    parser.add_argument("--base-port", type=int, default=19500)
    parser.add_argument("--acquisitions", type=int, default=30)
    parser.add_argument("--contending-clients", type=int, default=4)
    parser.add_argument("--failovers", type=int, default=5)
    args = parser.parse_args()
    if (args.acquisitions < 1 or args.failovers < 1 or not 2 <= args.contending_clients <= 8
            or not 1024 <= args.base_port <= 65522):
        parser.error("expected positive sample counts, 2-8 contending clients and a valid base port")

    build = args.build_directory.resolve()
    results = {
        "environment": {"kernel": platform.release(), "architecture": platform.machine(),
                        "python": platform.python_version()},
        "replicas": 3,
        "base_port": args.base_port,
        "workload_lease_ms": 120000,
        "lease_demo_ms": 5000,
        "hold_ms": 5,
        "busy_retry_ms": 5,
        "leader_poll_ms": 50,
        "correctness": exercise(build, args.base_port),
        **measure(build, args.base_port, args.acquisitions, args.contending_clients, args.failovers),
    }
    args.output.write_text(json.dumps(results, indent=2) + "\n")
    print(f"Saved results to {args.output}")


if __name__ == "__main__":
    main()
