// SPDX-License-Identifier: MIT
#include "parallel.hpp"

#include <algorithm>
#include <atomic>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

namespace formalrnm {

uint32_t resolveWorkerCount(uint32_t jobs, size_t taskCount) {
    if (taskCount <= 1)
        return 1;
    const uint32_t requested = jobs > 0 ? jobs : std::max(std::thread::hardware_concurrency(), 1u);
    return static_cast<uint32_t>(std::min<size_t>(requested, taskCount));
}

void runParallel(size_t taskCount, uint32_t jobs, const std::function<void(size_t)>& task) {
    const uint32_t workers = resolveWorkerCount(jobs, taskCount);
    if (workers <= 1) {
        for (size_t i = 0; i < taskCount; ++i)
            task(i);
        return;
    }

    std::atomic<size_t> next{0};
    std::mutex errorMutex;
    std::exception_ptr firstError;

    auto work = [&] {
        for (size_t i = next.fetch_add(1); i < taskCount; i = next.fetch_add(1)) {
            try {
                task(i);
            } catch (...) {
                const std::lock_guard<std::mutex> lock(errorMutex);
                if (!firstError)
                    firstError = std::current_exception();
                next.store(taskCount); // no further task starts
                return;
            }
        }
    };

    std::vector<std::thread> threads;
    threads.reserve(workers);
    for (uint32_t w = 0; w < workers; ++w)
        threads.emplace_back(work);
    for (auto& thread : threads)
        thread.join();
    if (firstError)
        std::rethrow_exception(firstError);
}

} // namespace formalrnm
