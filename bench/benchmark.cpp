// Throughput and latency benchmark for spsc::RingBuffer against a bounded
// std::mutex + std::queue baseline.
//
//   ./build/bench                          # defaults
//   ./build/bench --label padded-cached    # tag the CSV rows for this variant
//   taskset -c 2,4 ./build/bench           # Linux: pin to two physical cores
//
// Run it once per variant as you work through M3/M4 (unpadded, padded,
// padded+cached), passing a different --label each time; rows accumulate in
// results.csv and bench/plot.py turns them into charts.

#include <spsc/RingBuffer.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <vector>

#if defined(__linux__)
#include <pthread.h>
#include <sched.h>
#elif defined(__APPLE__)
#include <pthread.h>
#include <pthread/qos.h>
#endif

namespace {

using Clock = std::chrono::steady_clock;

constexpr std::size_t kCapacity = 1024;

// --------------------------------------------------------------------------
// Baseline: same bound as the ring buffer, so the comparison is like-for-like.
// An unbounded queue would let the producer run away and would not be a fair
// contrast.
// --------------------------------------------------------------------------
template <typename T, std::size_t Capacity>
class MutexQueue {
public:
    bool push(const T& item) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (queue_.size() >= Capacity - 1) {
            return false;
        }
        queue_.push(item);
        return true;
    }

    bool pop(T& out) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (queue_.empty()) {
            return false;
        }
        out = queue_.front();
        queue_.pop();
        return true;
    }

private:
    std::mutex mutex_;
    std::queue<T> queue_;
};

// --------------------------------------------------------------------------
// Thread placement.
//
// Linux gives real per-core pinning. macOS does not: pthread_setaffinity_np
// does not exist, and Apple Silicon exposes no affinity API at all. The only
// lever is the QoS class, which biases a thread towards the performance
// cluster without pinning it to a specific core. Numbers taken on macOS are
// therefore noisier than Linux ones -- say so in the README rather than
// pretending otherwise.
// --------------------------------------------------------------------------
void place_thread([[maybe_unused]] int core) {
#if defined(__linux__)
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(core, &set);
    pthread_setaffinity_np(pthread_self(), sizeof(set), &set);
#elif defined(__APPLE__)
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
}

const char* placement_description() {
#if defined(__linux__)
    return "pinned via pthread_setaffinity_np";
#elif defined(__APPLE__)
    return "QoS USER_INTERACTIVE (no per-core pinning available on macOS)";
#else
    return "default scheduling";
#endif
}

// --------------------------------------------------------------------------
// Throughput: both threads run flat out.
// --------------------------------------------------------------------------
template <typename Queue>
double run_throughput(std::size_t ops, std::size_t warmup) {
    Queue queue;

    auto producer_body = [&queue](std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) {
            while (!queue.push(i)) {
            }
        }
    };
    auto consumer_body = [&queue](std::size_t n) {
        std::uint64_t value = 0;
        for (std::size_t i = 0; i < n; ++i) {
            while (!queue.pop(value)) {
            }
        }
    };

    // Warm caches, branch predictors and CPU frequency before timing.
    {
        std::thread producer([&] {
            place_thread(2);
            producer_body(warmup);
        });
        place_thread(4);
        consumer_body(warmup);
        producer.join();
    }

    auto start = Clock::now();
    std::thread producer([&] {
        place_thread(2);
        producer_body(ops);
    });
    place_thread(4);
    consumer_body(ops);
    producer.join();
    auto end = Clock::now();

    auto elapsed_ns =
        std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count();
    return static_cast<double>(elapsed_ns) / static_cast<double>(ops);
}

// --------------------------------------------------------------------------
// Latency: one timestamp per message, measured end to end.
//
// The producer is paced rather than run flat out. Running flat out fills the
// queue and every measurement then includes the time the message spent
// queued behind the backlog -- that measures the backlog, not the handoff.
// Pacing keeps the queue shallow so the number reflects the cost of getting
// one message from one core to the other.
// --------------------------------------------------------------------------
struct Message {
    std::uint64_t seq;
    std::int64_t enqueued_ns;
};

void spin_for_ns(std::int64_t ns) {
    if (ns <= 0) {
        return;
    }
    auto deadline = Clock::now() + std::chrono::nanoseconds(ns);
    while (Clock::now() < deadline) {
    }
}

std::int64_t now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               Clock::now().time_since_epoch())
        .count();
}

template <typename Queue>
std::vector<std::int64_t> run_latency(std::size_t samples, std::int64_t gap_ns) {
    Queue queue;
    std::vector<std::int64_t> latencies;
    latencies.resize(samples);

    std::thread producer([&] {
        place_thread(2);
        for (std::size_t i = 0; i < samples; ++i) {
            spin_for_ns(gap_ns);
            Message message{i, now_ns()};
            while (!queue.push(message)) {
            }
        }
    });

    place_thread(4);
    for (std::size_t i = 0; i < samples; ++i) {
        Message message{};
        while (!queue.pop(message)) {
        }
        latencies[i] = now_ns() - message.enqueued_ns;
    }
    producer.join();

    std::sort(latencies.begin(), latencies.end());
    return latencies;
}

std::int64_t percentile(const std::vector<std::int64_t>& sorted, double p) {
    if (sorted.empty()) {
        return 0;
    }
    auto index = static_cast<std::size_t>(p * static_cast<double>(sorted.size() - 1));
    return sorted[index];
}

struct Result {
    std::string name;
    double ns_per_op;
    std::int64_t p50;
    std::int64_t p99;
    std::int64_t p999;
    std::vector<std::int64_t> sorted_latencies;
};

template <typename ThroughputQueue, typename LatencyQueue>
Result measure(const std::string& name, std::size_t ops, std::size_t warmup,
               std::size_t samples, std::int64_t gap_ns) {
    Result result;
    result.name = name;
    result.ns_per_op = run_throughput<ThroughputQueue>(ops, warmup);

    result.sorted_latencies = run_latency<LatencyQueue>(samples, gap_ns);
    result.p50 = percentile(result.sorted_latencies, 0.50);
    result.p99 = percentile(result.sorted_latencies, 0.99);
    result.p999 = percentile(result.sorted_latencies, 0.999);
    return result;
}

// The percentile curve, not just three points. Plotted with the tail expanded
// (see bench/plot.py) this is what shows where a queue's latency actually goes
// bad -- a mean or even a p99 hides it.
void write_latency_curve(const std::string& label,
                         const std::vector<Result>& results) {
    const std::string path = "latency_" + label + ".csv";
    std::FILE* file = std::fopen(path.c_str(), "w");
    if (file == nullptr) {
        std::printf("could not open %s for writing\n", path.c_str());
        return;
    }
    std::fprintf(file, "queue,percentile,latency_ns\n");

    static constexpr double kPercentiles[] = {
        0.01, 0.05, 0.10, 0.25, 0.50, 0.75, 0.90, 0.95,
        0.99, 0.995, 0.999, 0.9995, 0.9999};

    for (const auto& result : results) {
        for (double p : kPercentiles) {
            std::fprintf(file, "%s,%.4f,%lld\n", result.name.c_str(), p,
                         static_cast<long long>(percentile(result.sorted_latencies, p)));
        }
    }
    std::fclose(file);
    std::printf("wrote %s\n", path.c_str());
}

void write_csv(const char* path, const std::string& label,
               const std::vector<Result>& results) {
    bool exists = false;
    if (std::FILE* probe = std::fopen(path, "r")) {
        exists = true;
        std::fclose(probe);
    }

    std::FILE* file = std::fopen(path, "a");
    if (file == nullptr) {
        std::printf("could not open %s for writing\n", path);
        return;
    }
    if (!exists) {
        std::fprintf(file, "label,queue,ns_per_op,items_per_sec,p50_ns,p99_ns,p999_ns\n");
    }
    for (const auto& result : results) {
        std::fprintf(file, "%s,%s,%.2f,%.0f,%lld,%lld,%lld\n", label.c_str(),
                     result.name.c_str(), result.ns_per_op,
                     1e9 / result.ns_per_op,
                     static_cast<long long>(result.p50),
                     static_cast<long long>(result.p99),
                     static_cast<long long>(result.p999));
    }
    std::fclose(file);
    std::printf("\nappended %zu rows to %s (label: %s)\n", results.size(), path,
                label.c_str());
}

}  // namespace

int main(int argc, char** argv) {
    if (!spsc::RingBuffer<int, 8>::kImplemented) {
        std::printf(
            "RingBuffer is not implemented yet.\n\n"
            "Fill in push/pop/empty/full in include/spsc/RingBuffer.hpp, then\n"
            "set kImplemented = true. This harness is ready to measure it.\n");
        return 1;
    }

    std::string label = "default";
    const char* csv_path = "results.csv";
    std::size_t ops = 20'000'000;
    std::size_t warmup = 500'000;
    std::size_t samples = 200'000;
    std::int64_t gap_ns = 1000;

    for (int i = 1; i < argc; ++i) {
        auto next = [&](std::size_t& target) {
            if (i + 1 < argc) target = std::strtoull(argv[++i], nullptr, 10);
        };
        if (std::strcmp(argv[i], "--label") == 0 && i + 1 < argc) {
            label = argv[++i];
        } else if (std::strcmp(argv[i], "--csv") == 0 && i + 1 < argc) {
            csv_path = argv[++i];
        } else if (std::strcmp(argv[i], "--ops") == 0) {
            next(ops);
        } else if (std::strcmp(argv[i], "--samples") == 0) {
            next(samples);
        } else if (std::strcmp(argv[i], "--gap-ns") == 0 && i + 1 < argc) {
            gap_ns = std::strtoll(argv[++i], nullptr, 10);
        } else {
            std::printf("unknown argument: %s\n", argv[i]);
            return 2;
        }
    }

    std::printf("capacity      : %zu slots\n", kCapacity);
    std::printf("throughput    : %zu ops (after %zu warmup)\n", ops, warmup);
    std::printf("latency       : %zu samples, %lld ns producer gap\n", samples,
                static_cast<long long>(gap_ns));
    std::printf("threads       : %s\n", placement_description());
    std::printf("hw threads    : %u\n\n", std::thread::hardware_concurrency());

    std::vector<Result> results;
    results.push_back(
        measure<spsc::RingBuffer<std::uint64_t, kCapacity>,
                spsc::RingBuffer<Message, kCapacity>>("spsc::RingBuffer", ops,
                                                      warmup, samples, gap_ns));
    results.push_back(
        measure<MutexQueue<std::uint64_t, kCapacity>,
                MutexQueue<Message, kCapacity>>("std::mutex + std::queue", ops,
                                                warmup, samples, gap_ns));

    std::printf("%-26s %10s %12s %10s %10s %10s\n", "queue", "ns/op", "items/sec",
                "p50 (ns)", "p99 (ns)", "p99.9 (ns)");
    std::printf("%-26s %10s %12s %10s %10s %10s\n", "--------------------------",
                "----------", "------------", "----------", "----------",
                "----------");
    for (const auto& result : results) {
        std::printf("%-26s %10.2f %12.0f %10lld %10lld %10lld\n",
                    result.name.c_str(), result.ns_per_op, 1e9 / result.ns_per_op,
                    static_cast<long long>(result.p50),
                    static_cast<long long>(result.p99),
                    static_cast<long long>(result.p999));
    }

    write_csv(csv_path, label, results);
    write_latency_curve(label, results);
    return 0;
}
