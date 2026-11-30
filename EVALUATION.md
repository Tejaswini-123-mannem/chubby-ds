# Chubby Coordination Service Evaluation

Chubby coordinates exclusive named locks and small files across three Linux processes. Clients open sessions, renew leases, and receive fencing tokens when they acquire locks. This evaluation measures client-observed acquisition and failover latency and checks how the prototype behaves when clients pause, replicas crash, or a leader loses peer connectivity.

## Build and run

Use Linux with a C and C++17 compiler, CMake, pkg-config, libuv development headers, and Python 3. The first replica build downloads pinned versions of the Raft, HTTP, and JSON dependencies.

```bash
cmake -S . -B build -DCHUBBY_BUILD_REPLICAS=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
python3 -B evaluate.py build --output evaluation_results.json
```

The evaluation runner starts and cleans up the replicas and uses separate temporary data directories for each scenario and measurement trial. The output JSON contains individual acquisition samples with fencing tokens, counts of busy responses, individual failover trials, and the correctness scenario output. To use a different loopback port range, pass `--base-port`. [Raw results](evaluation_results.json) · [Evaluation runner](evaluate.py)

For a manual cluster, run these from the project folder and keep the three servers running. The commands use a fresh data directory. To test recovery, restart a replica with the same ID, base port, and directory.

```bash
data_dir=$(mktemp -d)
mkdir "$data_dir"/{1,2,3}
build/chubby_replica 1 19000 "$data_dir/1" &
build/chubby_replica 2 19000 "$data_dir/2" &
build/chubby_replica 3 19000 "$data_dir/3" &
```

Query ports `19011`, `19012`, and `19013` with `build/chubby_cli PORT status`. Use the port whose response reports `is_leader` as true. For example, if replica 1 is leader:

```bash
build/chubby_cli 19011 '{"operation":"open","request_id":"open-a","session_id":"A"}'
build/chubby_cli 19011 '{"operation":"acquire","request_id":"grant-a","session_id":"A","lock_name":"config"}'
build/chubby_cli 19011 '/read?kind=lock&name=config'
```

## How the measurements work

Acquisition latency starts immediately before the first acquisition attempt and ends when the caller receives a successful grant. For a busy lock, the sample includes committed `Busy` replies and the retry delays. The C++ driver uses one shared lock, holds it for 5 ms after each grant, and waits 5 ms after each `Busy` reply before issuing a new attempt. Each client uses a persistent HTTP connection. Session creation, the hold after the successful grant, and release are outside that acquisition's timed interval. [Workload driver](lock_workload.cpp)

Failover latency starts immediately before the harness sends `SIGKILL` to the leader. It ends when the replacement returns success for a fresh, committed session-open command. The harness queries replicas for leadership every 50 ms, so its polling delay is part of the measurement. The Raft library uses a 1,000 ms base election timeout and 100 ms heartbeats. The replica processes use a 10 ms event-loop timer to handle application requests. [Failure harness](replica_demo.py) · [Raft defaults](https://github.com/cowsql/raft/blob/v0.22.1/src/raft.c)

## Measured latency

The run used a Release build with GCC 13.3.0 and libuv 1.48.0 on one Intel Core i7-1165G7 host running Linux 6.14.0-35. All three replica processes and workload clients shared the same host and used loopback networking. The workload lease was 120 seconds, and the lease-expiry scenarios used five seconds. Each benchmark client acquired the lock 30 times.

| Measurement | Clients | Samples | Median | p95 |
|---|---:|---:|---:|---:|
| Uncontended acquisition | 1 | 30 | 91.0 ms | 93.2 ms |
| Contended acquisition | 4 | 120 | 363.9 ms | 474.9 ms |
| Leader crash to first committed response | 1 probe | 5 | 1,998.1 ms | 2,121.7 ms |

The uncontended client received zero `Busy` replies. The four contending clients received 349 `Busy` replies before completing their 120 grants. The p95 uses the nearest-rank method, so with five failover trials it is the slowest observed trial. [Raw samples and trial leaders](evaluation_results.json)

An initial run reached the election deadline after a leader crash. I configured distinct random seeds for concurrently started local replicas before collecting the reported run. All five failover trials in that run completed.

## Correctness checks

| Scenario | What the check verifies |
|---|---|
| Paused client | A's process stops with token 1. A's lease expires, B acquires token 2 and writes to the protected resource. A resumes, and its token 1 write is rejected. |
| Leader crash and full restart | An acquisition retry returns the original token through the replacement leader. B's ownership and token 2 survive a full cluster restart. The next grant is token 3. |
| Minority and healed partition | The harness drops Raft messages in both directions for the isolated replica while leaving its HTTP port reachable. It refuses a new grant, the two connected replicas make progress, and the old leader recognizes the new leader after healing. |
| Lease failover | A's renewed session remains active past the old leader's deadline. Replaying the same keepalive does not push the new deadline forward. A eventually expires and B acquires token 2. |
| Files and watches | A committed write wakes a watcher. A reconnecting watcher catches up by version, a minority cannot serve a file read, and the latest version survives restart. Six concurrent writes return distinct versions. |

Run the two main fault demonstrations individually with the following commands. The partition switch injects message drops at the Raft transport boundary. Both scenarios use independent replica processes and local data directories on one host. [Failure harness](replica_demo.py)

```bash
python3 replica_demo.py build/chubby_replica --fencing-writer build/resource_write
python3 replica_demo.py build/chubby_replica --partition
```

## Instrumented checks

All seven CTest checks passed in each of the AddressSanitizer and ThreadSanitizer builds. The builds used GCC with `-fsanitize=address` or `-fsanitize=thread` for C, C++, and linking, `-fno-omit-frame-pointer -fno-pie` for compilation, and `-no-pie` for linking. The AddressSanitizer run used `ASAN_OPTIONS=detect_leaks=0`. ThreadSanitizer needed `setarch "$(uname -m)" -R` for its process tree to avoid a runtime memory-mapping conflict on this host. The latency figures use the separate Release build.

## Guarantees and scope

The Raft library supplies leader election, quorum commit, log persistence, and snapshot transport. Chubby applies session, lock, token, file, and retry decisions in log order. The HTTP API responds to mutations after apply and confirms reads with a committed barrier. The separate resource persists the value and highest accepted token together, so once B's higher token is recorded, an older token can no longer overwrite its value. A lower token can still be accepted before the resource has seen a higher one.

Lease timers use a monotonic clock local to the leader. A replacement starts a fresh timer for each recovered session. Any expiry proposal already in the log still follows the Raft commit and lease-revision rules. The new timer can delay reassignment. Snapshots replay applied commands, so snapshot size and replay work grow with command history. The prototype assumes trusted participants, fixed membership, and crash or network faults. The latency figures describe only the single-host, local-disk configuration.
