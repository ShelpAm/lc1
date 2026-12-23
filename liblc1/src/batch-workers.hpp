#pragma once

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <future>
#include <mutex>
#include <thread>
#include <vector>

namespace lc1 {
// Single submitting thread. A run joins every task before returning, so
// callers may borrow input and write disjoint output ranges within the batch.
struct BatchWorkers {
    std::mutex mutex;
    std::condition_variable_any ready;
    std::vector<std::packaged_task<void()>> jobs;
    // Destroy/join workers before their queue and synchronization objects.
    std::vector<std::jthread> threads;

    explicit BatchWorkers(unsigned count) : jobs(count)
    {
        threads.reserve(count);
        for (unsigned i = 0; i < count; ++i)
            threads.emplace_back([this, i](std::stop_token stop) {
                for (;;) {
                    std::packaged_task<void()> job;
                    {
                        std::unique_lock lock{mutex};
                        if (!ready.wait(lock, stop, [&] { return jobs[i].valid(); }))
                            return;
                        job = std::move(jobs[i]);
                    }
                    job();
                }
            });
    }

    void run(std::function<void()> const &work)
    {
        std::vector<std::packaged_task<void()>> batch;
        std::vector<std::future<void>> results;
        batch.reserve(threads.size() + 1);
        results.reserve(threads.size() + 1);
        // Finish all potentially throwing allocations before publishing borrowed work.
        for (std::size_t i = 0; i <= threads.size(); ++i) {
            batch.emplace_back(work);
            results.push_back(batch.back().get_future());
        }
        {
            std::lock_guard lock{mutex};
            for (std::size_t i = 0; i < threads.size(); ++i)
                jobs[i] = std::move(batch[i]);
        }
        ready.notify_all();
        batch.back()();
        // Join the whole batch before propagating any worker's exception.
        for (auto &result : results)
            result.wait();
        for (auto &result : results)
            result.get();
    }
};

void distribute(BatchWorkers *workers, std::size_t count, std::size_t stride, auto const &process)
{
    if (!workers || count <= stride) {
        for (std::size_t i = 0; i < count; ++i)
            process(i);
        return;
    }
    std::atomic_size_t cursor{};
    workers->run([&] {
        for (auto begin = cursor.fetch_add(stride, std::memory_order_relaxed); begin < count;
             begin = cursor.fetch_add(stride, std::memory_order_relaxed)) {
            for (auto i = begin; i < std::min(begin + stride, count); ++i)
                process(i);
        }
    });
}
} // namespace lc1
