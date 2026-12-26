#include <thread>
#include <cstdlib>

#include <Lyra/JobSystem/Task.h>
#include <Lyra/JobSystem/JobScheduler.h>
#include <Lyra/JobSystem/JobClosurePool.h>
#include <Lyra/JobSystem/JobSystemInternal.h>

#include <Lyra/Utilities/Sync.h>
#include <Lyra/Utilities/Enums.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/Pointer.h>
#include <Lyra/Utilities/Collections.h>

#if defined(__APPLE__)
extern "C" void* objc_autoreleasePoolPush(void);
extern "C" void  objc_autoreleasePoolPop(void*);

struct AutoReleaseScope
{
    void* pool = nullptr;
    AutoReleaseScope() : pool(objc_autoreleasePoolPush()) {}
    ~AutoReleaseScope()
    {
        if (pool) {
            objc_autoreleasePoolPop(pool);
        }
    }
};
#endif

using namespace lyra;

#pragma region Types & Aliases
constexpr usize PRIORITY_COUNT = enum_count_v<JobPriority>;

using JobDeque            = ChaseLevDeque<Job>;
using JobDequeArray       = Array<JobDeque, PRIORITY_COUNT>;
using InjectionQueueArray = Array<ConcurrentJobQueue, PRIORITY_COUNT>;

struct WorkerState
{
    uint          id = 0;
    JobDequeArray deques;
};

using WorkerPtr  = Own<WorkerState>;
using WorkerList = Vector<WorkerPtr>;
using ThreadList = Vector<std::thread>;

struct SchedulerState
{
    std::thread::id     main_thread_id;
    Atomic<bool>        initialized               = false;
    Atomic<bool>        running                   = false;
    Atomic<uint>        active_workers            = 0;
    Atomic<uint>        active_background_workers = 0;
    uint                worker_count              = 0;
    uint                max_background_workers    = 0;
    WorkerList          workers;
    ThreadList          threads;
    InjectionQueueArray injection_queues;
    ConcurrentJobQueue  main_queue;
    Mutex               sleep_mutex;
    ConditionVariable   sleep_cv;
    CentralClosurePool  closure_pool;

    ~SchedulerState();
};
#pragma endregion Types& Aliases

#pragma region Internal Helpers
static SchedulerState                       g_scheduler;
static thread_local int                     g_tl_worker_index = -1;
static Atomic<JobScheduler::ExternalPumpFn> g_external_pump   = nullptr;

static bool has_any_work()
{
    for (const auto& q : g_scheduler.injection_queues) {
        if (!q.empty()) {
            return true;
        }
    }
    for (const auto& w : g_scheduler.workers) {
        for (const auto& d : w->deques) {
            if (!d.empty()) {
                return true;
            }
        }
    }
    return false;
}

static bool pop_job_for_worker(uint worker_id, Job& job, bool& is_background)
{
    auto& worker = *g_scheduler.workers[worker_id];

    // 1. check own deques in priority order
    for (usize p = 0; p < PRIORITY_COUNT; ++p) {
        if (p == static_cast<usize>(JobPriority::BACKGROUND)) {
            if (g_scheduler.active_background_workers.load(std::memory_order_relaxed) >= g_scheduler.max_background_workers) {
                continue;
            }
        }
        if (worker.deques[p].pop_bottom(job)) {
            is_background = (p == static_cast<usize>(JobPriority::BACKGROUND));
            return true;
        }
    }

    // 2. check global injection queues
    for (usize p = 0; p < PRIORITY_COUNT; ++p) {
        if (p == static_cast<usize>(JobPriority::BACKGROUND)) {
            if (g_scheduler.active_background_workers.load(std::memory_order_relaxed) >= g_scheduler.max_background_workers) {
                continue;
            }
        }
        if (g_scheduler.injection_queues[p].pop(job)) {
            is_background = (p == static_cast<usize>(JobPriority::BACKGROUND));
            return true;
        }
    }

    // 3. steal from other workers
    uint num_workers = g_scheduler.worker_count;
    if (num_workers > 1) {
        uint victim = (worker_id + 1) % num_workers;
        for (uint i = 0; i < num_workers - 1; ++i) {
            auto& peer = *g_scheduler.workers[victim];
            for (usize p = 0; p < PRIORITY_COUNT; ++p) {
                if (p == static_cast<usize>(JobPriority::BACKGROUND)) {
                    if (g_scheduler.active_background_workers.load(std::memory_order_relaxed) >= g_scheduler.max_background_workers)
                        continue;
                }
                if (peer.deques[p].steal(job)) {
                    is_background = (p == static_cast<usize>(JobPriority::BACKGROUND));
                    return true;
                }
            }
            victim = (victim + 1) % num_workers;
        }
    }

    return false;
}

static void worker_thread_main(uint worker_id)
{
    g_tl_worker_index = static_cast<int>(worker_id);

    while (g_scheduler.running.load(std::memory_order_relaxed)) {
        Job  job;
        bool is_background = false;
        g_scheduler.active_workers.fetch_add(1, std::memory_order_relaxed);
        if (pop_job_for_worker(worker_id, job, is_background)) {
            if (is_background) {
                g_scheduler.active_background_workers.fetch_add(1, std::memory_order_relaxed);
            }
#if defined(__APPLE__)
            AutoReleaseScope pool;
#endif
            job.execute();
            if (is_background) {
                g_scheduler.active_background_workers.fetch_sub(1, std::memory_order_relaxed);
            }
            g_scheduler.active_workers.fetch_sub(1, std::memory_order_relaxed);
            continue;
        }
        g_scheduler.active_workers.fetch_sub(1, std::memory_order_relaxed);

        // back off and sleep if no work is found
        UniqueLock lock(g_scheduler.sleep_mutex);
        if (has_any_work()) {
            continue;
        }
        g_scheduler.sleep_cv.wait_for(lock, std::chrono::microseconds(100), [&] {
            return !g_scheduler.running.load(std::memory_order_relaxed) || has_any_work();
        });
    }
}

bool lyra::assist_work()
{
    if (auto pump = g_external_pump.load(std::memory_order_relaxed)) {
        pump();
    }

    Job  job;
    bool is_background = false;
    if (g_tl_worker_index >= 0 && g_tl_worker_index < static_cast<int>(g_scheduler.worker_count)) {
        if (pop_job_for_worker(static_cast<uint>(g_tl_worker_index), job, is_background)) {
            g_scheduler.active_workers.fetch_add(1, std::memory_order_relaxed);
            job.execute();
            g_scheduler.active_workers.fetch_sub(1, std::memory_order_relaxed);
            return true;
        }
    } else {
        // main / external thread only steals from workers' deques to help with distributed parallel work
        for (const auto& w : g_scheduler.workers) {
            for (usize p = 0; p < PRIORITY_COUNT; ++p) {
                if (w->deques[p].steal(job)) {
                    g_scheduler.active_workers.fetch_add(1, std::memory_order_relaxed);
                    job.execute();
                    g_scheduler.active_workers.fetch_sub(1, std::memory_order_relaxed);
                    return true;
                }
            }
        }
        std::this_thread::yield();
    }
    return false;
}
#pragma endregion Internal Helpers

#pragma region JobScheduler
void JobScheduler::init(const JobSystemDescriptor& desc)
{
    if (g_scheduler.initialized.exchange(true)) {
        return;
    }

    g_scheduler.main_thread_id = std::this_thread::get_id();

    uint worker_count = desc.max_workers;
    if (worker_count == 0) {
        uint hw      = std::thread::hardware_concurrency();
        worker_count = hw > 1 ? hw - 1 : 1;
    }

    g_scheduler.worker_count = worker_count;

    uint bg_workers = desc.max_background_workers;
    if (bg_workers == 0) {
        bg_workers = std::max(1u, (worker_count > 2 ? worker_count - 2 : 1));
    } else {
        bg_workers = std::min(bg_workers, worker_count);
    }
    g_scheduler.max_background_workers = bg_workers;

    g_scheduler.active_workers.store(0, std::memory_order_relaxed);
    g_scheduler.active_background_workers.store(0, std::memory_order_relaxed);
    g_scheduler.running.store(true);

    g_scheduler.workers.reserve(worker_count);
    for (uint i = 0; i < worker_count; ++i) {
        auto w = std::make_unique<WorkerState>();
        w->id  = i;
        g_scheduler.workers.push_back(std::move(w));
    }

    g_scheduler.threads.reserve(worker_count);
    for (uint i = 0; i < worker_count; ++i) {
        g_scheduler.threads.emplace_back(worker_thread_main, i);
    }
}

void JobScheduler::shutdown()
{
    if (!g_scheduler.initialized.exchange(false)) {
        return;
    }

    g_scheduler.running.store(false);
    g_scheduler.sleep_cv.notify_all();

    for (auto& th : g_scheduler.threads) {
        if (th.joinable()) {
            th.join();
        }
    }

    g_scheduler.threads.clear();

    // Drain any jobs remaining in worker deques and global injection queues
    // so closures are destroyed/freed and wait_idle()/restart cannot hang or see stale work.
    bool drained_any = true;
    while (drained_any) {
        drained_any = false;
        for (auto& w : g_scheduler.workers) {
            for (auto& d : w->deques) {
                Job job;
                while (d.steal(job)) {
                    drained_any = true;
                    job.execute();
                }
            }
        }
        for (auto& q : g_scheduler.injection_queues) {
            if (q.drain() > 0) {
                drained_any = true;
            }
        }
    }

    g_scheduler.workers.clear();
    g_scheduler.main_queue.drain();
    g_scheduler.worker_count = 0;
    g_scheduler.active_workers.store(0, std::memory_order_relaxed);
    g_scheduler.active_background_workers.store(0, std::memory_order_relaxed);
}

SchedulerState::~SchedulerState()
{
    JobScheduler::shutdown();
    closure_pool.clear();
}

bool JobScheduler::is_initialized()
{
    return g_scheduler.initialized.load(std::memory_order_acquire);
}

bool JobScheduler::is_main_thread()
{
    return std::this_thread::get_id() == g_scheduler.main_thread_id;
}

bool JobScheduler::is_worker_thread()
{
    return g_tl_worker_index >= 0;
}

void JobScheduler::wait_idle()
{
    while (g_scheduler.initialized.load(std::memory_order_acquire) &&
           (has_any_work() || g_scheduler.active_workers.load(std::memory_order_relaxed) > 0 || !g_scheduler.main_queue.empty())) {
        if (is_main_thread()) {
            drain_main_thread(0);
        }
        assist_work();
        std::this_thread::yield();
    }
}

void JobScheduler::schedule(JobPriority priority, Job job)
{
    assert(is_initialized() && "JobScheduler must be initialized before scheduling jobs!");

    usize p = static_cast<usize>(priority);
    if (g_tl_worker_index >= 0 && g_tl_worker_index < static_cast<int>(g_scheduler.worker_count)) {
        if (!g_scheduler.workers[g_tl_worker_index]->deques[p].push_bottom(job)) {
            g_scheduler.injection_queues[p].push(job);
        }
    } else {
        g_scheduler.injection_queues[p].push(job);
    }

    g_scheduler.sleep_cv.notify_one();
}

void JobScheduler::schedule_main(Job job)
{
    assert(is_initialized() && "JobScheduler must be initialized before scheduling jobs!");
    g_scheduler.main_queue.push(job);
}

void JobScheduler::drain_main_thread(uint max_jobs)
{
    if (auto pump = g_external_pump.load(std::memory_order_relaxed)) {
        pump();
    }
    g_scheduler.main_queue.drain(max_jobs);
}

void JobScheduler::register_external_pump(ExternalPumpFn fn)
{
    g_external_pump.store(fn, std::memory_order_release);
}

static thread_local ThreadClosureCache g_tl_closure_cache;

void* JobScheduler::allocate_closure(usize size)
{
    if (size <= CLOSURE_BLOCK_SIZE) {
        if (g_tl_closure_cache.free_list) {
            auto b                       = g_tl_closure_cache.free_list;
            g_tl_closure_cache.free_list = b->next;
            g_tl_closure_cache.count--;
            return b;
        }
        return g_scheduler.closure_pool.allocate();
    }
    return ::operator new(size);
}

void JobScheduler::deallocate_closure(void* ptr, usize size)
{
    if (size <= CLOSURE_BLOCK_SIZE && ptr) {
        if (g_tl_closure_cache.count < ThreadClosureCache::MAX_CACHED) {
            auto b                       = static_cast<ClosureBlock*>(ptr);
            b->next                      = g_tl_closure_cache.free_list;
            g_tl_closure_cache.free_list = b;
            g_tl_closure_cache.count++;
            return;
        }
        g_scheduler.closure_pool.deallocate(ptr);
        return;
    }
    ::operator delete(ptr);
}
#pragma endregion JobScheduler

#pragma region Coroutine Awaiters
bool MainThreadAwaiter::await_ready() const noexcept
{
    return JobScheduler::is_main_thread();
}

void MainThreadAwaiter::await_suspend(CoroutineHandle<> handle) noexcept
{
    JobScheduler::schedule_main(Job{[](void* ptr) {
                                        CoroutineHandle<>::from_address(ptr).resume();
                                    },
        handle.address()});
}

bool WorkerAwaiter::await_ready() const noexcept
{
    return JobScheduler::is_worker_thread();
}

void WorkerAwaiter::await_suspend(CoroutineHandle<> handle) noexcept
{
    JobScheduler::schedule(priority, Job{[](void* ptr) {
                                             CoroutineHandle<>::from_address(ptr).resume();
                                         },
                                         handle.address()});
}
#pragma endregion Coroutine Awaiters
