// Correctness tests for spsc::RingBuffer.
//
//   ./build/tests            # unit tests + 10M-item stress test
//   ./build/tests 100000     # smaller stress run (use this under TSan)

#include <spsc/RingBuffer.hpp>

#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

namespace {

int g_failures = 0;
int g_checks = 0;

void check(bool cond, const char* what, int line) {
    ++g_checks;
    if (!cond) {
        ++g_failures;
        std::printf("  FAIL  line %d: %s\n", line, what);
    }
}

#define CHECK(cond) check((cond), #cond, __LINE__)

// 1. A fresh buffer is empty and not full.
void test_fresh_buffer_is_empty() {
    spsc::RingBuffer<int, 8> q;
    CHECK(q.empty());
    CHECK(!q.full());
}

// 2. One item round-trips and leaves the buffer empty.
void test_single_round_trip() {
    spsc::RingBuffer<int, 8> q;
    CHECK(q.push(42));
    CHECK(!q.empty());

    int out = 0;
    CHECK(q.pop(out));
    CHECK(out == 42);
    CHECK(q.empty());
}

// 3. Capacity-1 items fit; the next push is refused and full() agrees.
void test_fills_to_capacity_minus_one() {
    constexpr std::size_t kCap = 8;
    spsc::RingBuffer<int, kCap> q;

    for (std::size_t i = 0; i < kCap - 1; ++i) {
        CHECK(q.push(static_cast<int>(i)));
    }
    CHECK(q.full());
    CHECK(!q.push(999));  // refused, and must not overwrite

    // Everything that went in comes back out in order.
    for (std::size_t i = 0; i < kCap - 1; ++i) {
        int out = -1;
        CHECK(q.pop(out));
        CHECK(out == static_cast<int>(i));
    }
    CHECK(q.empty());
}

// 4. Wraparound: a capacity-4 buffer cycled well past its length.
void test_wraparound_preserves_fifo() {
    spsc::RingBuffer<int, 4> q;
    for (int i = 0; i < 10; ++i) {
        CHECK(q.push(i));
        int out = -1;
        CHECK(q.pop(out));
        CHECK(out == i);
        CHECK(q.empty());
    }
}

// 5. Interleaved pushes and pops keep strict FIFO order.
void test_interleaved_fifo() {
    spsc::RingBuffer<int, 8> q;
    std::vector<int> got;
    int out = -1;

    CHECK(q.push(1));
    CHECK(q.push(2));
    CHECK(q.pop(out));
    got.push_back(out);

    CHECK(q.push(3));
    CHECK(q.push(4));
    for (int i = 0; i < 3; ++i) {
        CHECK(q.pop(out));
        got.push_back(out);
    }

    CHECK(got.size() == 4);
    for (int i = 0; i < 4; ++i) {
        CHECK(got[static_cast<std::size_t>(i)] == i + 1);
    }
    CHECK(q.empty());
}

// 6. Two threads, N items, verified for loss, duplication and reordering.
bool test_concurrent_stress(std::size_t n) {
    spsc::RingBuffer<std::size_t, 1024> q;

    std::thread producer([&q, n] {
        for (std::size_t i = 0; i < n; ++i) {
            while (!q.push(i)) {
                // spin: queue full, consumer will drain it
            }
        }
    });

    std::size_t expected = 0;
    std::size_t mismatches = 0;
    for (std::size_t i = 0; i < n; ++i) {
        std::size_t got = 0;
        while (!q.pop(got)) {
            // spin: queue empty, producer will fill it
        }
        if (got != expected) {
            ++mismatches;
        }
        ++expected;
    }
    producer.join();

    CHECK(mismatches == 0);
    CHECK(q.empty());

    if (mismatches != 0) {
        std::printf("  %zu of %zu items arrived out of order or corrupted\n",
                    mismatches, n);
        return false;
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    if (!spsc::RingBuffer<int, 8>::kImplemented) {
        std::printf(
            "RingBuffer is not implemented yet.\n\n"
            "Fill in push/pop/empty/full in include/spsc/RingBuffer.hpp, then\n"
            "set kImplemented = true. These tests and the benchmark harness\n"
            "are already written and will exercise it as soon as you do.\n");
        return 1;
    }

    std::size_t stress_n = 10'000'000;
    if (argc > 1) {
        stress_n = std::strtoull(argv[1], nullptr, 10);
    }

    std::printf("unit tests...\n");
    test_fresh_buffer_is_empty();
    test_single_round_trip();
    test_fills_to_capacity_minus_one();
    test_wraparound_preserves_fifo();
    test_interleaved_fifo();

    std::printf("stress test (%zu items, 1024-slot queue)...\n", stress_n);
    test_concurrent_stress(stress_n);

    std::printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
