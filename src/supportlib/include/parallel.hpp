// SPDX-License-Identifier: MIT
//
// Runs independent tasks on several threads.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

namespace formalrnm {

/// Number of threads for `taskCount` tasks: `jobs`, or one per hardware thread when `jobs` is 0,
/// and never more than there are tasks.
uint32_t resolveWorkerCount(uint32_t jobs, size_t taskCount);

/// Calls `task(i)` for every `i` in `[0, taskCount)` on up to `resolveWorkerCount(jobs, taskCount)`
/// threads. After an exception no further task starts, and the first one is rethrown.
void runParallel(size_t taskCount, uint32_t jobs, const std::function<void(size_t)>& task);

} // namespace formalrnm
