# Chubby-Inspired Distributed Lock Service

**Distributed Systems Project 35**  
**Implementation and Evaluation Report**

## Abstract

This project implements a C++17 coordination service for exclusive named locks and small files. Three replicas use Raft to agree on mutations and recover committed state. Client sessions have renewable leases, and each successful lock acquisition issues an increasing fencing token that a separate resource uses to reject stale writes. The implementation passed the paused-client, leader crash, restart, partition, and watch-reconnect scenarios. On a single Linux host, median acquisition latency was 91.0 ms with one client and 363.9 ms with four clients sharing a lock. Median time from killing the leader to the first successful committed response was 1,998.1 ms across five trials.

## 1. Problem and objectives

A distributed worker can pause after acquiring a lock and resume after its session has expired. Another worker may already hold the lock by then. The coordination service must preserve committed ownership across replica failures and release locks when sessions expire. The protected resource must enforce the order of grants when clients write. The prototype targets fixed membership, trusted participants, and crash and network faults on three local Linux processes.

## 2. Architecture and implementation

| Component | Implementation |
|---|---|
| Replica server and CLI | Three C++17 replica processes with fixed membership, separate data directories, and a loopback HTTP/JSON API. The CLI sends commands and reads leader status. |
| Consensus | cowsql Raft v0.22.1 supplies leader election, replication, durable Raft storage, and snapshot transport. A majority requires two of the three replicas. |
| Coordination state machine | Deterministically applies session, lock, lease, and file commands in committed log order. The leader replies to a mutation after commit and application. |
| Protected resource | A separate command-line writer persists the highest accepted token and the corresponding value per key. |
| Evaluation harness | Python launches replica processes and injects faults. A C++ workload driver measures acquisition latency. CTest registers the correctness checks. |

[Replica server](replica.cpp) · [Coordination state machine](coordination.h) · [Raft adapter](replicated_coordination.h) · [Protected resource](protected_resource.h)

### 2.1 Sessions, locks, and retries

A client opens a session and sends renewals while it works. An active session can acquire a free named lock and receives the next token for that lock. Release clears the owner and preserves the token counter. The service records each mutation’s request ID and result. Repeating the same request returns its original result, while reusing an ID with different arguments is rejected. A client that receives `Busy` uses a fresh ID for another acquisition attempt.

The leader uses a monotonic clock to schedule expiry. A committed renewal advances the lease revision. An expiry command carries the revision it observed, so a renewal applied first makes the older expiry stale. A matching expiry releases the session’s locks after it commits. On election, a replacement leader starts a full local lease interval for recovered sessions. This can delay reassignment and avoids relying on the previous leader’s clock. Expiry proposals already in the log still follow Raft’s commit rules and the revision check.

### 2.2 Fencing and persistence

When the protected resource receives a write, it compares the supplied token to the highest token stored for that key. The resource serializes the comparison and update under a file lock. It persists the token and value together through atomic file replacement, so reopening the resource preserves the comparison threshold. In the paused-client demonstration, B’s successful write with token 2 establishes that threshold. A’s later write with token 1 is rejected.

Each replica stores Raft metadata and log segments in its own data directory. The application snapshot contains the ordered, applied commands. Restore replays those commands to reconstruct sessions, lock owners, token counters, files, and cached request results. This lets Raft compact old log segments while snapshot size and replay cost continue to grow with application history.

### 2.3 Small files and watches

An active session can write a named file of up to 16 KiB. Each successful write increments that file’s version. The leader commits a Raft barrier before returning file or lock state, so reads require a reachable majority. A long-poll watch waits for a change from the client’s last observed version or returns a timeout. After reconnecting, a client supplies its last version, receives the latest version if it changed, and rereads the resource. Lock watches distinguish acquisition from release even when both refer to the same fencing token.

## 3. Evaluation method

The Release build ran on one Intel Core i7-1165G7 Linux host using GCC 13.3.0 and libuv 1.48.0. All three replicas and the clients shared the host and used loopback networking. Each benchmark client performed 30 successful acquisitions on one lock, holding it for 5 ms after each grant and waiting 5 ms after each `Busy` response before retrying.

Acquisition latency starts immediately before the first attempt and ends on a successful grant reply. It includes contention retries and excludes the subsequent hold and release. Failover latency starts immediately before the harness sends `SIGKILL` to the leader and ends on the replacement’s first successful response to a fresh session-open command. Leadership polling uses a 50 ms interval. The p95 uses the nearest-rank method.

## 4. Results

| Measurement | Clients | Samples | Median | p95 |
|---|---:|---:|---:|---:|
| Uncontended lock acquisition | 1 | 30 | 91.0 ms | 93.2 ms |
| Contended lock acquisition | 4 | 120 | 363.9 ms | 474.9 ms |
| Leader crash to first committed response | 1 probe | 5 | 1,998.1 ms | 2,121.7 ms |

The uncontended run received zero `Busy` replies. The four-client run received 349 `Busy` replies while completing 120 acquisitions. The contended median was approximately four times the uncontended median under this workload. With five failover trials, the reported p95 is the slowest observed trial. An initial run reached the election deadline after a leader crash. The implementation then assigned distinct random seeds to concurrently started replicas, and all five reported trials completed.

| Correctness scenario | Observed result |
|---|---|
| Paused client | A’s lease expired while its process was stopped. B wrote with token 2. A resumed, and its token 1 write was rejected. |
| Leader crash and full restart | The replacement returned the original token on retry. B retained ownership across a full restart, and the next grant used token 3. |
| Live partition | The isolated leader’s HTTP endpoint stayed reachable while its Raft traffic was dropped. It refused a new grant, the majority continued, and the old leader rejoined as a follower after healing. |
| Lease failover | A survived the old leader’s deadline, and replaying its prior renewal did not extend the lease. B acquired the lock after A expired. |
| Files and watches | A watcher caught up from version 2 to version 25 after the leader changed. Version 25 survived restart. A lone replica refused a read, and six concurrent writes received distinct versions. |

All seven registered CTest checks passed in separate AddressSanitizer and ThreadSanitizer builds. The AddressSanitizer run disabled leak detection. ThreadSanitizer ran with address randomization disabled for its process tree to avoid a host runtime mapping conflict.

[Evaluation details](EVALUATION.md) · [Raw benchmark samples and correctness output](evaluation_results.json)

## 5. Limitations and conclusion

The benchmark numbers describe one host, one shared lock, and the stated workload. The failover sample is small. The lease policy can extend takeover time after elections, the snapshots grow with command history, and the protected resource can accept a stale owner’s token until it has recorded a higher token for that key.

The prototype demonstrated that committed grants and token ordering survive leader changes and restarts. Its quorum rule blocked new grants in the isolated minority, and the separate resource rejected the resumed stale writer after accepting the newer token.

## 6. Reproduction

```bash
cmake -S . -B build -DCHUBBY_BUILD_REPLICAS=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
python3 -B evaluate.py build --output build/evaluation_results.json
```

[Setup and CLI walkthrough](README.md) · [Raft library source](https://github.com/cowsql/raft/tree/v0.22.1) · [Project proposal](Chubby_Project_Proposal.pdf)
