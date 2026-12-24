// SPDX-License-Identifier: MIT
#include "option_registry.hpp"

#include "parse_number.hpp"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <type_traits>

namespace formalrnm {

namespace {

template <typename Value>
auto& memberOf(auto& job, Value ConvertOptions::* member) {
    return job.convert.*member;
}
template <typename Value>
auto& memberOf(auto& job, Value CheckOptions::* member) {
    return job.check.*member;
}

/// Calls `fn` with a reference to the member of `job` that holds the option.
template <typename Fn>
decltype(auto) withField(const OptionSpec& spec, auto& job, Fn&& fn) {
    return std::visit([&](auto member) { return fn(memberOf(job, member)); }, spec.field);
}

std::string quoted(std::string_view s) { return "'" + std::string(s) + "'"; }

bool parseBool(std::string_view text, std::string_view label) {
    static constexpr std::array<std::string_view, 6> kTrue{"1",    "true", "True",
                                                           "TRUE", "on",   "yes"};
    static constexpr std::array<std::string_view, 6> kFalse{"0",     "false", "False",
                                                            "FALSE", "off",   "no"};
    if (std::ranges::find(kTrue, text) != kTrue.end())
        return true;
    if (std::ranges::find(kFalse, text) != kFalse.end())
        return false;
    throw std::invalid_argument("invalid boolean value for " + quoted(label) + ": " +
                                quoted(text));
}

Engine parseEngine(std::string_view text) {
    if (auto engine = engineFromString(text))
        return *engine;
    throw std::invalid_argument("unknown engine " + quoted(text) + " (expected " +
                                std::string(kEngineNames) + ")");
}

uint64_t parseNumber(const OptionSpec& spec, std::string_view text, std::string_view label) {
    if (auto value = parseUint<uint64_t>(text, spec.min, spec.max))
        return *value;
    const std::string expected =
        spec.max == UINT64_MAX
            ? "non-negative integer"
            : "integer in [" + std::to_string(spec.min) + ", " + std::to_string(spec.max) + "]";
    throw std::invalid_argument("invalid value for " + quoted(label) + ": " + quoted(text) +
                                " (expected " + expected + ")");
}

} // namespace

bool OptionSpec::isBool() const {
    return std::holds_alternative<bool ConvertOptions::*>(field) ||
           std::holds_alternative<bool CheckOptions::*>(field);
}

bool OptionSpec::isNumber() const {
    return !isBool() && !std::holds_alternative<Engine CheckOptions::*>(field);
}

bool OptionSpec::affectsConversion() const {
    return std::holds_alternative<bool ConvertOptions::*>(field) ||
           std::holds_alternative<uint32_t ConvertOptions::*>(field);
}

std::string OptionSpec::get(const JobConfig& job) const {
    return withField(*this, job, [](const auto& value) -> std::string {
        using T = std::remove_cvref_t<decltype(value)>;
        if constexpr (std::is_same_v<T, bool>)
            return value ? "1" : "0";
        else if constexpr (std::is_same_v<T, Engine>)
            return toString(value);
        else
            return std::to_string(value);
    });
}

void OptionSpec::set(JobConfig& job, std::string_view text, std::string_view label) const {
    if (label.empty())
        label = name;
    withField(*this, job, [&](auto& value) {
        using T = std::remove_cvref_t<decltype(value)>;
        if constexpr (std::is_same_v<T, bool>)
            value = parseBool(text, label);
        else if constexpr (std::is_same_v<T, Engine>)
            value = parseEngine(text);
        else
            value = static_cast<T>(parseNumber(*this, text, label));
    });
}

const std::vector<OptionSpec>& optionSpecs() {
    static const std::vector<OptionSpec> kSpecs = {
        {
            .name = "depth",
            .tclCommand = "set_depth",
            .tclAlias = "",
            .valueSyntax = "<N>",
            .description = "Set BMC unrolling depth / max k (preserves elaboration)",
            .field = &CheckOptions::depth,
            .min = 1,
            .max = 100000,
        },
        {
            .name = "engine",
            .tclCommand = "set_engine",
            .tclAlias = "",
            .valueSyntax = "<bmc|kinduction|spacer>",
            .description = "Select verification engine",
            .field = &CheckOptions::engine,
        },
        {
            .name = "coi",
            .tclCommand = "set_coi",
            .tclAlias = "",
            .valueSyntax = "<bool>",
            .description = "Enable/disable Cone-of-Influence pruning",
            .field = &CheckOptions::enableCoi,
        },
        {
            .name = "vacuity",
            .tclCommand = "set_vacuity",
            .tclAlias = "",
            .valueSyntax = "<bool>",
            .description = "Enable/disable vacuity & assume sanity checks",
            .field = &CheckOptions::checkVacuity,
        },
        {
            .name = "strict_vacuity",
            .tclCommand = "set_strict_vacuity",
            .tclAlias = "",
            .valueSyntax = "<bool>",
            .description = "Fail prove on inconsistent assumes / vacuous asserts",
            .field = &CheckOptions::strictVacuity,
        },
        {
            .name = "show_trace",
            .tclCommand = "set_show_trace",
            .tclAlias = "",
            .valueSyntax = "<bool>",
            .description = "Print counterexamples and cover traces as tables",
            .field = &CheckOptions::showTrace,
        },
        {
            .name = "show_monitors",
            .tclCommand = "set_show_monitors",
            .tclAlias = "",
            .valueSyntax = "<bool>",
            .description = "Include internal monitors in traces/VCD",
            .field = &CheckOptions::showMonitors,
        },
        {
            .name = "simple_path",
            .tclCommand = "set_simple_path",
            .tclAlias = "",
            .valueSyntax = "<bool>",
            .description = "Enable/disable simple-path state-distinctness in k-Induction",
            .field = &CheckOptions::simplePath,
        },
        {
            .name = "timeout_ms",
            .tclCommand = "set_timeout",
            .tclAlias = "set_timeout_ms",
            .valueSyntax = "<ms>",
            .description = "Set per-solver-call timeout in ms (0 = unlimited)",
            .field = &CheckOptions::timeoutMs,
            .max = 86400000,
        },
        {
            .name = "rlimit",
            .tclCommand = "set_rlimit",
            .tclAlias = "",
            .valueSyntax = "<N>",
            .description = "Set per-solver-call Z3 resource limit (0 = unlimited)",
            .field = &CheckOptions::rlimit,
        },
        {
            .name = "jobs",
            .tclCommand = "set_jobs",
            .tclAlias = "",
            .valueSyntax = "<N>",
            .description = "Set parallel property worker count (0 = auto, 1 = serial)",
            .field = &CheckOptions::jobs,
            .max = 1024,
        },
        {
            .name = "auto_async_reset",
            .tclCommand = "set_auto_async_reset",
            .tclAlias = "",
            .valueSyntax = "<bool>",
            .description = "Auto-infer State::init from structural async reset edges",
            .field = &ConvertOptions::autoAsyncReset,
        },
        {
            .name = "multiclock",
            .tclCommand = "set_multiclock",
            .tclAlias = "",
            .valueSyntax = "<bool>",
            .description = "Model clocks as signals: multiple/derived clocks and @(sig) events",
            .field = &ConvertOptions::multiClock,
        },
        {
            .name = "max_loop_iterations",
            .tclCommand = "set_max_loop_iterations",
            .tclAlias = "",
            .valueSyntax = "<N>",
            .description = "Set static loop unroll cap during AST conversion",
            .field = &ConvertOptions::maxLoopIterations,
            .min = 1,
            .max = 100000,
        },
        {
            .name = "max_inline_depth",
            .tclCommand = "set_max_inline_depth",
            .tclAlias = "",
            .valueSyntax = "<N>",
            .description = "Set function/resolver call inline depth cap",
            .field = &ConvertOptions::maxInlineDepth,
            .min = 1,
            .max = 1024,
        },
    };
    return kSpecs;
}

const OptionSpec* findOption(std::string_view name) {
    const auto& specs = optionSpecs();
    const auto it = std::ranges::find(specs, name, &OptionSpec::name);
    return it != specs.end() ? &*it : nullptr;
}

const OptionSpec& requireOption(std::string_view name) {
    if (const auto* spec = findOption(name))
        return *spec;
    throw std::invalid_argument("unknown session option: " + quoted(name));
}

} // namespace formalrnm
