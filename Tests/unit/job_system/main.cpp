#include "helper.h"

#include <Lyra/JobSystem/JobSystem.h>

using namespace lyra;

TEST_CASE("jobs::job_system" * doctest::description("Job System and Coroutine Tests"))
{
    struct ScopedJobSystem
    {
        ScopedJobSystem() { JobScheduler::init({.max_workers = 4}); }
        ~ScopedJobSystem() { JobScheduler::shutdown(); }
    } job_system_scope;

    SUBCASE("basic_job_scheduling")
    {
        Atomic<int> counter_val = 0;

        for (int i = 0; i < 100; ++i) {
            JobScheduler::schedule([&counter_val] {
                counter_val.fetch_add(1, memory_order_relaxed);
            });
        }

        JobScheduler::wait_idle();

        CHECK_EQ(counter_val.load(), 100);
    }

    SUBCASE("coroutine_task_return_value")
    {
        auto compute = []() -> Task<int> {
            co_return 100 + 42;
        };

        int result = sync_wait(compute());
        CHECK_EQ(result, 142);
    }

    SUBCASE("coroutine_chain_symmetric_transfer")
    {
        auto step3 = []() -> Task<int> {
            co_return 42;
        };

        auto step2 = [&]() -> Task<int> {
            int v = co_await step3();
            co_return v + 1;
        };

        auto step1 = [&]() -> Task<int> {
            int v = co_await step2();
            co_return v * 2;
        };

        int result = sync_wait(step1());
        CHECK_EQ(result, 86);
    }

    SUBCASE("parallel_for")
    {
        constexpr usize count = 50000;
        Vector<int>     data(count, 0);

        auto parallel_job = [&]() -> Task<void> {
            co_await parallel_for(static_cast<usize>(0), count, [&](usize i) {
                data[i] = static_cast<int>(i * 3);
            },
                512);
        };

        sync_wait(parallel_job());

        bool correct = true;
        for (usize i = 0; i < count; ++i) {
            if (data[i] != static_cast<int>(i * 3)) {
                correct = false;
                break;
            }
        }
        CHECK(correct);
    }

    SUBCASE("main_thread_hop")
    {
        auto hop_test = []() -> Task<bool> {
            CHECK(JobScheduler::is_main_thread());

            co_await JobScheduler::worker(JobPriority::NORMAL);
            bool was_worker = !JobScheduler::is_main_thread();

            co_await JobScheduler::main_thread();
            bool is_main = JobScheduler::is_main_thread();

            co_return was_worker&& is_main;
        };

        bool ok = sync_wait(hop_test());
        CHECK(ok);
    }

    SUBCASE("when_all")
    {
        Atomic<int> completed{0};

        auto task_a = [&]() -> Task<void> {
            completed.fetch_add(10, memory_order_relaxed);
            co_return;
        };

        auto task_b = [&]() -> Task<void> {
            completed.fetch_add(20, memory_order_relaxed);
            co_return;
        };

        auto task_c = [&]() -> Task<void> {
            completed.fetch_add(30, memory_order_relaxed);
            co_return;
        };

        auto joined = [&]() -> Task<void> {
            co_await when_all(task_a(), task_b(), task_c());
        };

        sync_wait(joined());
        CHECK_EQ(completed.load(), 60);
    }

    SUBCASE("wait_idle")
    {
        Atomic<int> count{0};

        for (int i = 0; i < 50; ++i) {
            JobScheduler::schedule([&count] {
                count.fetch_add(1, memory_order_relaxed);
            });
        }

        JobScheduler::wait_idle();

        CHECK_EQ(count.load(), 50);
    }

    SUBCASE("batch_awaiter")
    {
        Atomic<int>    sum{0};
        constexpr uint batch_count = 20;

        auto test_batch = [&]() -> Task<int> {
            auto awaiter = make_ref<BatchAwaiter>(batch_count);
            for (uint i = 0; i < batch_count; ++i) {
                JobScheduler::schedule([awaiter, &sum] {
                    sum.fetch_add(1, memory_order_relaxed);
                    awaiter->finish();
                });
            }
            co_await *awaiter;
            co_return sum.load();
        };

        int res = sync_wait(test_batch());
        CHECK_EQ(res, 20);
    }

    SUBCASE("job_promise")
    {
        JobPromise<int> promise;
        auto            task = promise.get_task();

        JobScheduler::schedule([p = promise]() mutable {
            p.set_value(777);
        });

        int result = sync_wait(std::move(task));
        CHECK_EQ(result, 777);
    }

    SUBCASE("dispatch_cpu")
    {
        auto test_dispatch = []() -> Task<int> {
            // dispatch typed
            int v = co_await dispatch([] {
                return 40 + 2;
            });

            // dispatch void
            Atomic<bool> flag{false};
            co_await dispatch([&flag] {
                flag.store(true, memory_order_release);
            });

            CHECK(flag.load());
            co_return v;
        };

        int res = sync_wait(test_dispatch());
        CHECK_EQ(res, 42);
    }

    SUBCASE("dispatch_composition_when_all")
    {
        auto composed = []() -> Task<void> {
            Atomic<int> accum{0};

            auto t1 = dispatch([&accum] {
                accum.fetch_add(10, memory_order_relaxed);
            });
            auto t2 = dispatch([&accum] {
                accum.fetch_add(20, memory_order_relaxed);
            });
            auto t3 = dispatch([&accum] {
                accum.fetch_add(30, memory_order_relaxed);
            });

            co_await when_all(std::move(t1), std::move(t2), std::move(t3));
            CHECK_EQ(accum.load(), 60);
        };

        sync_wait(composed());
    }
}

TEST_CASE("jobs::shutdown_drain_and_restart" * doctest::description("Shutdown drains queued injection work and allows clean restart"))
{
    JobScheduler::init({.max_workers = 1});

    Atomic<bool> first_started{false};
    Atomic<bool> release_first{false};
    Atomic<int>  executed{0};

    JobScheduler::schedule([&] {
        first_started.store(true, std::memory_order_release);
        while (!release_first.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        executed.fetch_add(1, std::memory_order_relaxed);
    });

    while (!first_started.load(std::memory_order_acquire)) {
        std::this_thread::yield();
    }

    // With max_workers = 1 and worker 0 blocked, this job remains in the global injection queue.
    JobScheduler::schedule(JobPriority::BACKGROUND, [&] {
        executed.fetch_add(1, std::memory_order_relaxed);
    });

    std::thread releaser([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        release_first.store(true, std::memory_order_release);
    });

    auto start = std::chrono::steady_clock::now();
    JobScheduler::shutdown();
    auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();

    releaser.join();

    CHECK_LT(elapsed_ms, 5000);
    CHECK_EQ(executed.load(), 2);

    // wait_idle() after shutdown must return immediately without spinning.
    auto wait_start = std::chrono::steady_clock::now();
    JobScheduler::wait_idle();
    auto wait_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - wait_start).count();
    CHECK_LT(wait_ms, 1000);

    // Clean restart must accept and execute new work.
    JobScheduler::init({.max_workers = 2});
    Atomic<int> restarted_count{0};
    JobScheduler::schedule([&] {
        restarted_count.fetch_add(1, std::memory_order_relaxed);
    });
    JobScheduler::wait_idle();
    CHECK_EQ(restarted_count.load(), 1);

    JobScheduler::shutdown();
}
