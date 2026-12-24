// SPDX-License-Identifier: MIT
// Shared helpers for proverlib unit tests.
#pragma once

#include "report.hpp"

#include <string>

#if defined(__SANITIZE_ADDRESS__)
#define FORMALRNM_ASAN_ENABLED 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define FORMALRNM_ASAN_ENABLED 1
#else
#define FORMALRNM_ASAN_ENABLED 0
#endif
#else
#define FORMALRNM_ASAN_ENABLED 0
#endif

namespace formalrnm::test {

/// Returns nullptr if the report has no result for property `name`.
inline const PropertyResult* findResult(const CheckReport& report, const std::string& name) {
    for (const auto& r : report.results) {
        if (r.name == name)
            return &r;
    }
    return nullptr;
}

} // namespace formalrnm::test
