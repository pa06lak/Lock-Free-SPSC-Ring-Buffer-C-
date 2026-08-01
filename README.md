# Lock-Free SPSC Ring Buffer (C++20)

A header-only, wait-free single-producer/single-consumer queue for passing
messages between two threads with no locks, no allocation on the hot path, and
no syscalls.

## What & why

A bounded circular buffer shared by exactly two threads: one that only pushes
and one that only pops. It is the pipe you want on a hot path — a feed handler
parsing market-data messages hands each one to a strategy thread without either
side ever entering the kernel or waiting on a lock. A blocked thread means a
context switch, and a context switch costs microseconds that a latency-sensitive
system does not have.

## Design

> **These sections are the point of the project — write them yourself.**
> Everything below is a prompt, not content. Each bullet maps to a question in
> §9 of the build guide, and each is something an interviewer will ask you to
> defend out loud. Text you did not write is text you cannot defend.

- **Power-of-two capacity, wrap by bitmask rather than modulo.** What does
  `& (Capacity - 1)` replace, and why is that meaningfully cheaper?
- **One slot always left empty.** What ambiguity does this resolve? What is the
  usable capacity as a result, and what is the alternative scheme?
- **Memory ordering.** The core of the write-up. Name the six accesses, give the
  ordering you chose for each, and identify the two synchronizes-with edges.
  For each edge, state precisely which store pairs with which load and what
  that pairing guarantees. Then explain why `seq_cst` — correct but slower —
  was not necessary, and why loading your *own* index can be `relaxed`.
- **False sharing.** Why do two indices on one cache line destroy throughput
  when two cores touch them? Where does that happen here, how did you fix it,
  and what did the fix measure? See the note below about this machine's cache
  line size — it is not the textbook 64 bytes.
- **Index caching.** Why is a stale, non-atomic cache of the other side's index
  safe? The argument is about which *direction* the real index can move.
- **Wait-free, not merely lock-free.** Define both and say which this is, and
  why the absence of a retry loop is what settles it.

## Correctness

- Five single-threaded unit tests: fresh-buffer state, single round trip,
  filling to capacity−1 and refusing the next push, wraparound FIFO on a
  capacity-4 buffer cycled well past its length, and interleaved push/pop
  ordering.
- A two-thread stress test passing 10,000,000 items, asserting every item
  arrives exactly once and in order — no loss, no duplication, no reordering.
- Validated race-free under ThreadSanitizer (see the build note below; the
  stock macOS toolchain cannot do this).

```
cmake -B build && cmake --build build
./build/tests
```

## Benchmarks

**TODO — fill in from your own runs.** Record each variant as you work through
the milestones, tagging the run so the rows accumulate:

```
./build/bench --label unpadded
./build/bench --label padded-64
./build/bench --label padded-128
./build/bench --label padded-cached
python3 bench/plot.py --label padded-cached
```

Hardware: Apple M4, 10 cores (4 performance + 6 efficiency), macOS 26.5.
Compiler: TODO. Thread placement: TODO — see the caveat below.

| Queue                    | ns/op | p50 (ns) | p99 (ns) | p99.9 (ns) |
|--------------------------|-------|----------|----------|------------|
| This (padded + cached)   |       |          |          |            |
| This (padded, no cache)  |       |          |          |            |
| This (no padding)        |       |          |          |            |
| `std::mutex + std::queue`|       |          |          |            |

![Throughput](bench/throughput.png)
![Latency distribution](bench/latency.png)

TODO — one paragraph on what surprised you. The false-sharing gap and the
shape of the tail are the usual candidates.

### Methodology, and where it is weak

Being straight about the limits of a measurement reads better than overclaiming.

- **Latency is measured with a paced producer, not a saturated one.** Running
  the producer flat out fills the queue, and every sample then includes time
  spent queued behind a backlog — that measures the backlog, not the handoff.
  The harness inserts a gap (`--gap-ns`, default 1000) to keep the queue
  shallow so the number reflects the cost of moving one message between cores.
- **Percentiles, not means.** p50/p99/p99.9 are reported and the chart expands
  the tail. A mean hides exactly the behaviour that matters.
- **Each measurement is warmed up** (500k operations by default) so caches,
  branch predictors and CPU frequency have settled before timing starts.
- **The baseline is bounded to the same capacity** as the ring buffer. An
  unbounded `std::queue` would let the producer run away and would not be a
  like-for-like contrast.
- **Thread pinning is unavailable on this machine.** macOS does not implement
  `pthread_setaffinity_np`, and Apple Silicon exposes no affinity API at all,
  so the harness falls back to a QoS class that biases threads toward the
  performance cores without pinning them. This M4 is also heterogeneous — 4
  performance cores and 6 efficiency cores — so a thread landing on the wrong
  cluster shows up in the tail as scheduler noise rather than queue cost. The
  harness does real per-core pinning under Linux (`taskset -c 2,4 ./build/bench`);
  **if these numbers are going in front of an interviewer, take them on a Linux
  box.** Quote the macOS numbers only with this caveat attached.
- **End-to-end latency includes the clock read itself** (`steady_clock::now()`
  is tens of nanoseconds) and scheduling, not purely queue mechanics.

## Build & run

```
cmake -B build && cmake --build build
./build/tests                 # unit tests + 10M-item stress test
./build/tests 100000          # shorter stress run
./build/bench --label mine    # throughput + latency, appends to results.csv
python3 bench/plot.py --label mine
```

Linux, for benchmark numbers worth quoting:

```
taskset -c 2,4 ./build/bench --label linux-pinned
```

### ThreadSanitizer on macOS

The sanitizer runtime shipped with Apple's Command Line Tools segfaults on
macOS 26 — even on an empty `main`. Use Homebrew LLVM, and point it at the
newest SDK the Command Line Tools actually provide, since it looks for one this
machine does not have:

```
brew install llvm
cmake -B build-tsan -DSPSC_TSAN=ON \
  -DCMAKE_CXX_COMPILER=/opt/homebrew/opt/llvm/bin/clang++ \
  -DCMAKE_OSX_SYSROOT=$(xcrun --show-sdk-path)
cmake --build build-tsan
./build-tsan/tests 200000     # TSan is ~10x slower; shrink the stress run
```

### A note on cache line size

`sysctl hw.cachelinesize` reports **128** bytes on this M4, not the 64 that
most write-ups assume. `alignas(64)` may therefore not fully separate the two
indices here. Measure the padding at both 64 and 128 and report both — a
measured result that contradicts the textbook constant is a better story than
the constant.
