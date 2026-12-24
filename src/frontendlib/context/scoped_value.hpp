// SPDX-License-Identifier: MIT
//
// Temporary changes to the state of the conversion.
#pragma once

#include <utility>

namespace formalrnm::frontend {

/// Sets a variable for the lifetime of this object and restores the old value afterwards.
template <typename T>
class ScopedValue {
public:
    ScopedValue(T& var, T value) : var_(var), prev_(std::exchange(var, std::move(value))) {}
    ~ScopedValue() { var_ = std::move(prev_); }

    ScopedValue(const ScopedValue&) = delete;
    ScopedValue& operator=(const ScopedValue&) = delete;

private:
    T& var_;
    T prev_;
};

} // namespace formalrnm::frontend
