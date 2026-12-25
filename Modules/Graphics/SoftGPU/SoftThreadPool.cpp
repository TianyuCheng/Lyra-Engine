#include <cstdlib>
#include <algorithm>
#include "SoftThreadPool.h"

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#endif

using namespace lyra;
using namespace lyra::softgpu;

static inline void cpu_relax()
{
#if defined(__x86_64__) || defined(_M_X64)
    _mm_pause();
#elif defined(__aarch64__) || defined(_M_ARM64)
#if defined(_MSC_VER)
    __yield();
#else
    asm volatile("yield" ::: "memory");
#endif
#else
    std::this_thread::yield();
#endif
}

SoftThreadPool::~SoftThreadPool()
{
    shutdown();
}

void SoftThreadPool::init(uint thread_count)
{
    shutdown();
    stop.store(false, memory_order_relaxed);

    if (thread_count == 0) {
        // check environment variable override
        const char* env_threads = std::getenv("LYRA_SOFTGPU_THREADS");
        if (env_threads && *env_threads) {
            thread_count = static_cast<uint>(std::atoi(env_threads));
        } else {
            thread_count = std::thread::hardware_concurrency();
        }
    }
    if (thread_count < 1) thread_count = 1;
    thread_count = std::min(thread_count, 64u);

    // spawn thread_count - 1 background workers (caller thread also participates in work)
    workers.reserve(thread_count - 1);
    for (uint i = 0; i < thread_count - 1; ++i) {
        workers.emplace_back(&SoftThreadPool::worker_loop, this, i);
    }
}

void SoftThreadPool::shutdown()
{
    if (stop.load(memory_order_relaxed)) return;
    {
        UniqueLock lock(mutex);
        stop.store(true, memory_order_seq_cst);
        cv_work.notify_all();
    }
    for (auto& w : workers) {
        if (w.joinable()) {
            w.join();
        }
    }
    workers.clear();
}

void SoftThreadPool::dispatch_work(uint count, SoftTaskDesc task)
{
    current_task = task;
    total_count  = count;
    next_index.store(0, memory_order_relaxed);
    remaining.store(count, memory_order_relaxed);
    active_workers.store(static_cast<uint>(workers.size()), memory_order_release);
    generation.fetch_add(1, memory_order_seq_cst);

    if (sleeping_workers.load(memory_order_seq_cst) > 0) {
        UniqueLock lock(mutex);
        cv_work.notify_all();
    }

    // calling thread participates
    while (true) {
        uint idx = next_index.fetch_add(1, memory_order_relaxed);
        if (idx >= count) break;
        task.execute(idx);
        remaining.fetch_sub(1, memory_order_acq_rel);
    }

    // short spin-wait before parking on condition variable
    constexpr int MAX_SPINS = 2000;
    for (int spin = 0; spin < MAX_SPINS; ++spin) {
        if (remaining.load(memory_order_acquire) == 0 &&
            active_workers.load(memory_order_acquire) == 0) {
            current_task = {};
            return;
        }
        cpu_relax();
    }

    // wait until all work is done and all workers have exited their loop
    UniqueLock lock(mutex);
    cv_done.wait(lock, [&] {
        return remaining.load(memory_order_acquire) == 0 &&
               active_workers.load(memory_order_acquire) == 0;
    });
    current_task = {};
}

void SoftThreadPool::worker_loop(uint worker_id)
{
    (void)worker_id;
    uint local_gen = 0;
    while (true) {
        // short spin-wait to catch back-to-back dispatches without kernel wake latency
        constexpr int MAX_SPINS = 4000;
        bool          ready     = false;
        for (int spin = 0; spin < MAX_SPINS; ++spin) {
            if (stop.load(memory_order_acquire) || generation.load(memory_order_acquire) != local_gen) {
                ready = true;
                break;
            }
            cpu_relax();
        }

        if (!ready) {
            UniqueLock lock(mutex);
            sleeping_workers.fetch_add(1, memory_order_seq_cst);
            cv_work.wait(lock, [&] {
                return stop.load(memory_order_seq_cst) || generation.load(memory_order_seq_cst) != local_gen;
            });
            sleeping_workers.fetch_sub(1, memory_order_acq_rel);
        }

        if (stop.load(memory_order_acquire)) {
            break;
        }

        local_gen               = generation.load(memory_order_acquire);
        SoftTaskDesc local_task = current_task;
        uint         count      = total_count;

        while (true) {
            uint idx = next_index.fetch_add(1, memory_order_relaxed);
            if (idx >= count) break;
            local_task.execute(idx);
            remaining.fetch_sub(1, memory_order_acq_rel);
        }

        if (active_workers.fetch_sub(1, memory_order_acq_rel) == 1) {
            UniqueLock lock(mutex);
            cv_done.notify_all();
        }
    }
}
