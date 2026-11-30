"""Run Chubby's local failure scenarios with three replica processes."""

import argparse
from concurrent.futures import ThreadPoolExecutor
from http.client import HTTPException
import json
import os
from pathlib import Path
import signal
import subprocess
from tempfile import TemporaryDirectory
import time
from urllib.error import HTTPError, URLError
from urllib.parse import urlencode
from urllib.request import ProxyHandler, Request, build_opener


LOOPBACK = build_opener(ProxyHandler({}))


def request(base, replica, command=None, endpoint=None):
    if endpoint is None:
        endpoint = "status" if command is None else "command"
    url = f"http://127.0.0.1:{base + 10 + replica}/{endpoint}"
    body = None if command is None else json.dumps(command).encode()
    try:
        message = Request(url, body, {"Content-Type": "application/json"})
        with LOOPBACK.open(message, timeout=6) as response:
            return response.status, json.load(response)
    except HTTPError as error:
        with error:
            return error.code, json.load(error)


def expect(response, status, token=None):
    code, body = response
    if code != 200 or body.get("status") != status or (
        token is not None and body.get("token") != token
    ):
        raise AssertionError(f"Expected {status}, token {token}. Got {response}")


def command(operation, request_id, session_id, **fields):
    return dict(operation=operation, request_id=request_id, session_id=session_id, **fields)


def verify_leases(base, first, leader, stop, lease_seconds):
    expect(request(base, first, command("open", "open-a", "A")), "ok")
    expect(request(base, first, command("acquire", "grant-a", "A", lock_name="config")), "ok", 1)
    time.sleep(lease_seconds / 2)
    renewal = command("renew", "renew-a", "A")
    code, body = request(base, first, renewal)
    if code != 200 or body.get("lease_revision") != 2:
        raise AssertionError(f"A's renewal did not advance the revision: {body}")
    old_deadline = time.monotonic() + lease_seconds
    time.sleep(lease_seconds / 2)

    stop(first)
    replacement = leader()
    elected = time.monotonic()
    expect(request(base, replacement, command("open", "open-b", "B")), "ok")
    forced = command("expire", "forced", "A", lease_revision=2)
    if request(base, replacement, forced) != (400, {"status": "reserved_command"}):
        raise AssertionError("The public API accepted an expiry command")

    attempt = 0
    survived_old_deadline = False
    deadline = elected + lease_seconds + 5
    while time.monotonic() < deadline:
        expect(request(base, replacement, command("renew", f"keep-b-{attempt}", "B")), "ok")
        observed = time.monotonic()
        code, body = request(
            base, replacement, command("acquire", f"take-b-{attempt}", "B", lock_name="config")
        )
        if body.get("status") == "ok":
            expect((code, body), "ok", 2)
            if time.monotonic() < elected + lease_seconds - 0.6:
                raise AssertionError("A expired before the replacement leader's grace period")
            if not survived_old_deadline:
                raise AssertionError("Did not observe A holding the lock past its old deadline")
            expect(request(base, replacement, command("renew", "fresh-a", "A")), "expired_session")
            print("A survived failover, stopped renewing, and expired. B acquired token 2")
            return
        expect((code, body), "busy")
        if observed >= old_deadline + 0.25 and observed < elected + lease_seconds - 0.6:
            survived_old_deadline = True
        # A lost its original reply and keeps retrying the same request. The
        # cached result must not renew the lease a second time.
        code, body = request(base, replacement, renewal)
        if code != 200 or body.get("lease_revision") != 2:
            raise AssertionError(f"Renewal retry changed its result: {body}")
        attempt += 1
        time.sleep(0.15)
    raise AssertionError("B could not acquire after A stopped renewing")


def verify_files(base, first, leader, start, stop, processes, directory):
    def read(replica, kind="file", name="config"):
        endpoint = "read?" + urlencode(dict(kind=kind, name=name))
        return request(base, replica, endpoint=endpoint)

    def watch(replica, since, kind="file"):
        endpoint = "watch?" + urlencode(dict(kind=kind, name="config", since=since))
        return request(base, replica, endpoint=endpoint)

    def write(replica, version):
        mutation = command("write_file", f"write-{version}", "A",
                           file_name="config", contents=f"value {version}")
        code, body = request(base, replica, mutation)
        if code != 200 or body.get("status") != "ok" or body.get("version") != str(version):
            raise AssertionError(f"Unexpected write response: {code}, {body}")

    def check(actual, **expected):
        if actual != (200, expected):
            raise AssertionError(f"Expected {expected}, got {actual}")

    expect(request(base, first, command("open", "open-a", "A")), "ok")
    check(read(first), status="not_found", version="0")
    oversized = command("write_file", "large", "A", file_name="config", contents="x" * 16385)
    if request(base, first, oversized) != (400, {"status": "invalid_command"}):
        raise AssertionError("Expected an oversized write to be rejected")
    write(first, 1)
    with ThreadPoolExecutor(max_workers=1) as clients:
        waiting = clients.submit(watch, first, "1")
        time.sleep(0.2)
        if waiting.done():
            raise AssertionError("Watch returned while the version was unchanged")
        write(first, 2)
        check(waiting.result(), status="changed", version="2")
        check(read(first), status="ok", version="2", contents="value 2")
        write(first, 2)
        check(watch(first, "2"), status="timeout", version="2")
        print("A committed write woke the watcher. Retrying the write kept version 2")

        expect(request(base, first, command("acquire", "grant-a", "A", lock_name="config")), "ok", 1)
        check(watch(first, "0", "lock"), status="changed", version="1:held")
        check(read(first, "lock"), status="ok", version="1:held", owner="A")
        expect(request(base, first, command("release", "release-a", "A", lock_name="config")), "ok")
        check(watch(first, "1:held", "lock"), status="changed", version="1:free")
        check(read(first, "lock"), status="ok", version="1:free", owner=None)

        disconnected = clients.submit(watch, first, "2")
        time.sleep(0.2)
        if disconnected.done():
            raise AssertionError("Watch finished before the leader was stopped")
        stop(first)
        try:
            disconnected.result()
        except (OSError, HTTPException):
            pass
        else:
            raise AssertionError("Expected the old leader's watch connection to close")

    replacement = leader()
    for version in range(3, 26):
        write(replacement, version)
    check(watch(replacement, "2"), status="changed", version="25")
    check(read(replacement), status="ok", version="25", contents="value 25")
    check(watch(replacement, "25"), status="timeout", version="25")
    if not any((directory / str(replacement)).glob("snapshot-*")):
        raise AssertionError("Expected file writes to trigger a snapshot")
    print("After reconnecting, the watcher caught up from version 2 to version 25")

    stop(next(replica for replica in processes if replica != replacement))
    if read(replacement)[0] != 503:
        raise AssertionError("A replica without a majority served a file read")
    stop(replacement)
    for replica in (1, 2, 3):
        start(replica)
    restored = leader()
    check(read(restored), status="ok", version="25", contents="value 25")
    print("A lone replica refused reads. After restart, the cluster recovered file version 25")

    def parallel_write(number):
        mutation = command("write_file", f"parallel-{number}", "A",
                           file_name="config", contents=str(number))
        code, body = request(base, restored, mutation)
        expect((code, body), "ok")
        return int(body["version"])

    with ThreadPoolExecutor(max_workers=6) as clients:
        versions = sorted(clients.map(parallel_write, range(6)))
    if versions != list(range(26, 32)):
        raise AssertionError(f"Concurrent writes returned incorrect versions: {versions}")
    print("Six concurrent writes each received their own version")


def verify_fencing(base, leader, directory, writer, lease_seconds):
    expect(request(base, leader, command("open", "open-a", "A")), "ok")
    expect(request(base, leader, command("open", "open-b", "B")), "ok")
    acquire_a = command("acquire", "take-a", "A", lock_name="config")
    expect(request(base, leader, acquire_a), "ok", 1)
    resource = directory / "resource"
    resource.mkdir()
    # Stop the holder process before it can send the write carrying token 1.
    paused = subprocess.Popen(
        ["sh", "-c", 'kill -STOP "$$"; exec "$@"', "paused-client",
         writer, resource, "config", "1", "A's delayed write"],
        stdout=subprocess.PIPE, text=True,
    )
    try:
        state = os.waitid(os.P_PID, paused.pid, os.WSTOPPED | os.WEXITED | os.WNOWAIT)
        if state.si_code != os.CLD_STOPPED:
            raise AssertionError("The writer exited before it could be paused")
        deadline = time.monotonic() + lease_seconds + 5
        attempt = 0
        while time.monotonic() < deadline:
            expect(request(base, leader, command("renew", f"renew-b-{attempt}", "B")), "ok")
            result = request(
                base, leader, command("acquire", f"take-b-{attempt}", "B", lock_name="config")
            )
            if result[1].get("status") == "ok":
                expect(result, "ok", 2)
                break
            expect(result, "busy")
            attempt += 1
            time.sleep(0.2)
        else:
            raise AssertionError("B could not acquire after the paused client's lease expired")
        subprocess.run([writer, resource, "config", "2", "B's write"], timeout=5, check=True)
        paused.send_signal(signal.SIGCONT)
        output, _ = paused.communicate(timeout=5)
        if paused.returncode != 2 or output.strip() != "Stale token":
            raise AssertionError(f"Expected stale token rejection, got {output}")
        if (resource / "config").read_text() != "2\nB's write":
            raise AssertionError("Resumed client changed the protected value")
        print("Paused A expired. B wrote with token 2. Resumed A's token 1 was rejected")
    finally:
        if paused.poll() is None:
            paused.kill()
            paused.communicate(timeout=5)


def verify_partition(base, first, leader, partition_file):
    expect(request(base, first, command("open", "open-a", "A")), "ok")
    expect(request(base, first, command("open", "open-b", "B")), "ok")
    expect(request(base, first, command("acquire", "grant-a", "A", lock_name="config")), "ok", 1)
    partition_file.write_text(str(first))
    minority = command("acquire", "minority-grant", "A", lock_name="minority")
    if request(base, first, minority)[0] != 503:
        raise AssertionError("The isolated leader acknowledged a grant")
    replacement = leader(exclude={first})
    expect(
        request(base, replacement, command("acquire", "busy-b", "B", lock_name="config")), "busy"
    )
    expect(request(base, replacement, command("release", "release-a", "A", lock_name="config")), "ok")
    expect(
        request(base, replacement, command("acquire", "grant-b", "B", lock_name="config")), "ok", 2
    )
    partition_file.unlink()
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline:
        _, status = request(base, first)
        if status.get("leader_id") == replacement and not status.get("is_leader"):
            print(f"Isolated replica {first} refused a grant. Majority elected {replacement}, issued"
                  " token 2, and the old leader rejoined as a follower")
            return
        time.sleep(0.05)
    raise AssertionError("The isolated replica did not recognize the new leader after healing")


def run(binary, base, directory, leases=False, files=False, *,
        partition=False, fencing_writer=None, workload=None, failover=False):
    processes = {}
    lease_seconds = 5
    partition_file = directory / "partition"

    def start(replica):
        data = directory / str(replica)
        data.mkdir(exist_ok=True)
        with (directory / f"{replica}.log").open("ab") as output:
            arguments = [binary, str(replica), str(base), str(data)]
            if leases or fencing_writer:
                arguments.append(str(1000 * lease_seconds))
            if workload:
                arguments.append("120000")
            env = os.environ.copy()
            env.pop("CHUBBY_TEST_PARTITION_FILE", None)
            if partition:
                env["CHUBBY_TEST_PARTITION_FILE"] = str(partition_file)
            processes[replica] = subprocess.Popen(arguments, stdout=output, stderr=output, env=env)

    def stop(replica):
        process = processes.pop(replica)
        started = time.monotonic()
        process.kill()
        process.wait(timeout=5)
        return started

    def leader(exclude=()):
        deadline = time.monotonic() + 15
        observed = {}
        while time.monotonic() < deadline:
            for replica, process in processes.items():
                if process.poll() is not None:
                    raise RuntimeError((directory / f"{replica}.log").read_text())
                try:
                    _, body = request(base, replica)
                except (URLError, TimeoutError) as error:
                    observed[replica] = str(error)
                    continue
                observed[replica] = body
                if replica not in exclude and body.get("is_leader"):
                    return replica
            time.sleep(0.05)
        raise RuntimeError(f"No leader elected. Last responses: {observed}")

    try:
        for replica in (1, 2, 3):
            start(replica)
        first = leader()
        if leases:
            verify_leases(base, first, leader, stop, lease_seconds)
            return
        if files:
            verify_files(base, first, leader, start, stop, processes, directory)
            return
        if fencing_writer:
            verify_fencing(base, first, directory, fencing_writer, lease_seconds)
            return
        if partition:
            verify_partition(base, first, leader, partition_file)
            return
        if workload:
            executable, clients, acquisitions = workload
            output = subprocess.check_output(
                [executable, str(base + 10 + first), str(clients), str(acquisitions)],
                timeout=100, text=True,
            )
            return json.loads(output)
        if failover:
            expect(request(base, first, command("open", "open-before", "A")), "ok")
            started = stop(first)
            replacement = leader()
            expect(request(base, replacement, command("open", "open-after", "B")), "ok")
            return {"ms": (time.monotonic() - started) * 1000,
                    "previous_leader": first, "replacement_leader": replacement}
        follower = next(replica for replica in processes if replica != first)
        open_a = command("open", "open-a", "A")
        if request(base, follower, open_a) != (503, {"status": "not_leader"}):
            raise AssertionError("Expected the follower to return not_leader")
        expect(request(base, first, open_a), "ok")
        expect(request(base, first, command("open", "open-b", "B")), "ok")
        acquire_a = command("acquire", "config-a", "A", lock_name="config")
        expect(request(base, first, acquire_a), "ok", 1)
        print(f"Replica {first} committed A's acquisition with token 1")

        stop(first)
        replacement = leader()
        expect(request(base, replacement, acquire_a), "ok", 1)
        expect(request(base, replacement, command("acquire", "busy-b", "B", lock_name="config")), "busy")
        expect(request(base, replacement, command("release", "release-a", "A", lock_name="config")), "ok")
        acquire_b = command("acquire", "config-b", "B", lock_name="config")
        expect(request(base, replacement, acquire_b), "ok", 2)
        print(f"Replica {replacement} preserved A's grant and issued token 2 to B")

        for number in range(24):
            expect(request(base, replacement, command("renew", f"renew-{number}", "B")), "ok")
        if not any((directory / str(replacement)).glob("snapshot-*")):
            raise AssertionError("Expected a snapshot on disk")
        print(f"Replica {replacement} wrote a snapshot to disk")

        stop(next(replica for replica in processes if replica != replacement))
        lone_attempt = command("acquire", "isolated-a", "A", lock_name="fresh")
        if request(base, replacement, lone_attempt)[0] != 503:
            raise AssertionError("Replica without a majority acknowledged a grant")
        print("The isolated replica could not acknowledge a new grant")

        stop(replacement)
        for replica in (1, 2, 3):
            start(replica)
        restored = leader()
        expect(request(base, restored, acquire_b), "ok", 2)
        expect(request(base, restored, command("acquire", "restart-a", "A", lock_name="config")), "busy")
        expect(request(base, restored, command("release", "release-b", "B", lock_name="config")), "ok")
        expect(request(base, restored, command("acquire", "next-a", "A", lock_name="config")), "ok", 3)
        print("After all replicas restarted, B still owned config and the next grant was token 3")
    finally:
        for replica in list(processes):
            stop(replica)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("replica_binary", type=Path)
    parser.add_argument("--base-port", type=int, default=19000)
    scenario = parser.add_mutually_exclusive_group()
    scenario.add_argument("--leases", action="store_true", help="run the Phase 5 lease failover scenario")
    scenario.add_argument("--files", action="store_true", help="run the Phase 6 files and watches scenario")
    scenario.add_argument("--partition", action="store_true", help="isolate the live leader's Raft links")
    scenario.add_argument("--fencing-writer", type=Path, help="run the paused-client test with resource_write")
    args = parser.parse_args()
    with TemporaryDirectory(prefix="chubby-replicas-") as temp:
        run(args.replica_binary.resolve(), args.base_port, Path(temp), args.leases, args.files,
            partition=args.partition,
            fencing_writer=args.fencing_writer.resolve() if args.fencing_writer else None)
