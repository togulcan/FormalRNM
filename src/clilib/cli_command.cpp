// SPDX-License-Identifier: MIT
#include "cli_command.hpp"

#include <stdexcept>

namespace formalrnm {

void ResetOverride::applyTo(ConvertOptions& convert) const {
    if (none) {
        convert.reset.reset();
        convert.autoAsyncReset = false;
    } else if (signal) {
        const bool configured = convert.reset ? convert.reset->activeLow : true;
        convert.reset =
            ResetConfig{.signal = *signal, .activeLow = activeLow.value_or(configured)};
    } else if (activeLow) {
        if (!convert.reset) {
            throw std::runtime_error(
                "'--reset-active-low'/'--reset-active-high' requires '--reset <signal>'");
        }
        convert.reset->activeLow = *activeLow;
    }
}

bool CliCommand::hasOverrides() const {
    return !overrides.empty() || reset.none || reset.signal || reset.activeLow;
}

void CliCommand::applyOverrides(JobConfig& target) const {
    for (const auto& change : overrides)
        change(target);
    reset.applyTo(target.convert);
}

} // namespace formalrnm
