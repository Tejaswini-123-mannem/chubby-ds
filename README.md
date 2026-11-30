# Chubby

Chubby is a C++17 prototype of a distributed lock and small-file coordination service. Three local Linux processes replicate session, lock, and file changes through Raft. Clients can acquire exclusive named locks, renew a session while they work, and watch for changes to a file or lock.

A successful lock acquisition returns a **fencing token**. If client A pauses and its lease expires, client B can acquire the same lock with a higher token. Once B writes to the protected resource, that resource rejects a later write from A carrying the older token.

## Build

You’ll need Linux, a C and C++17 compiler, CMake 3.16 or later, pkg-config, libuv development headers, and Python 3 for the demos. The first cluster build downloads pinned Raft, HTTP, and JSON dependencies.

```bash
cmake -S . -B build -DCHUBBY_BUILD_REPLICAS=ON -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build build -j
```

The build creates `build/compile_commands.json` with the include paths and flags an editor can use for C++ diagnostics.

## Run the demos

Each cluster demo starts three replicas, creates temporary data directories, and stops the processes when it finishes.

```bash
# Leader crash, loss of quorum, and full cluster restart
python3 replica_demo.py build/chubby_replica

# Pause a client, let its lease expire, then reject its stale write
python3 replica_demo.py build/chubby_replica --fencing-writer build/resource_write

# Lease renewal across a leader change
python3 replica_demo.py build/chubby_replica --leases

# Versioned files and watches, including reconnect and recovery
python3 replica_demo.py build/chubby_replica --files

# Isolate a live leader's Raft links, then heal the partition
python3 replica_demo.py build/chubby_replica --partition
```

The demos use loopback and default to base port `19000`. Pass `--base-port` to use another range. Run the registered tests with `ctest --test-dir build --output-on-failure`.

## Try the CLI

Start one replica in each of three terminals. Use the same base port and a separate data directory per replica. The last argument sets a two-minute lease for this walkthrough. The server defaults to 30 seconds when that argument is omitted.

```bash
# Terminal 1
mkdir -p build/data/1
build/chubby_replica 1 19000 build/data/1 120000

# Terminal 2
mkdir -p build/data/2
build/chubby_replica 2 19000 build/data/2 120000

# Terminal 3
mkdir -p build/data/3
build/chubby_replica 3 19000 build/data/3 120000
```

In another terminal, check which HTTP port reports `"is_leader":true`.

```bash
for port in 19011 19012 19013; do
  build/chubby_cli "$port" status
done
```

Set `leader_port` to that port, then open a session, acquire and inspect a lock, and release it. Use fresh session and request IDs for another walkthrough against the same data directories.

```bash
leader_port=19011 # Replace with the elected leader's HTTP port

build/chubby_cli "$leader_port" '{"operation":"open","request_id":"open-a","session_id":"A"}'
build/chubby_cli "$leader_port" '{"operation":"acquire","request_id":"take-a","session_id":"A","lock_name":"config"}'
build/chubby_cli "$leader_port" '/read?kind=lock&name=config'
build/chubby_cli "$leader_port" '{"operation":"release","request_id":"release-a","session_id":"A","lock_name":"config"}'
```

For a longer session, send `renew` with a fresh request ID before the lease expires. After an unknown outcome, resend the same command with the same request ID to recover its result. After a `Busy` reply, use a fresh request ID for a new attempt. Stop each server with Ctrl+C. To recover its state, restart it with the same ID, base port, and data directory.

## How the pieces fit together

| Component | Responsibility |
|---|---|
| [Replica server](replica.cpp) and [Raft adapter](replicated_coordination.h) | Submit mutations to Raft, reply after commit and apply, persist checkpoints, and confirm reads through a quorum. |
| [Coordination state machine](coordination.h) and [lock](lock.h) | Apply session commands, manage lock ownership and fencing tokens, deduplicate retries, and store files up to 16 KiB with versions. |
| [Protected resource](protected_resource.h) and [writer](resource_write.cpp) | Persist a value together with the highest accepted token for its key and reject writes carrying older tokens. |

The prototype uses fixed membership and tests crash and network faults on a single host. A replacement leader starts fresh timers for recovered sessions. Snapshots replay committed application commands, so snapshot size grows with command history.

## Evaluation

The evaluator runs the fault scenarios and measures median and p95 acquisition latency with and without contention, plus the time to the first committed operation after a leader crash. [Evaluation report](EVALUATION.md) · [Recorded results](evaluation_results.json)

```bash
python3 -B evaluate.py build --output build/evaluation_results.json
```
