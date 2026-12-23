// SPDX-License-Identifier: MIT
#include "session_options.hpp"

#include "session.hpp"

#include <charconv>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace formalrnm {

namespace {

bool parseBoolValue(std::string_view s, std::string_view name) {
    if (s == "1" || s == "true" || s == "True" || s == "TRUE" || s == "on" || s == "yes")
        return true;
    if (s == "0" || s == "false" || s == "False" || s == "FALSE" || s == "off" || s == "no")
        return false;
    throw std::invalid_argument("invalid boolean value for '" + std::string(name) + "': '" +
                                std::string(s) + "'");
}

uint32_t parseUint32Value(std::string_view s, std::string_view name, uint32_t minVal,
                          uint32_t maxVal) {
    uint64_t val = 0;
    auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), val);
    if (ec != std::errc{} || ptr != s.data() + s.size() || val < minVal || val > maxVal) {
        throw std::invalid_argument("invalid value for '" + std::string(name) + "': '" +
                                    std::string(s) + "' (expected integer in [" +
                                    std::to_string(minVal) + ", " + std::to_string(maxVal) + "])");
    }
    return static_cast<uint32_t>(val);
}

uint64_t parseUint64Value(std::string_view s, std::string_view name) {
    uint64_t val = 0;
    auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), val);
    if (ec != std::errc{} || ptr != s.data() + s.size()) {
        throw std::invalid_argument("invalid non-negative integer for '" + std::string(name) +
                                    "': '" + std::string(s) + "'");
    }
    return val;
}

Engine parseEngineValue(std::string_view s) {
    if (auto engine = engineFromString(s))
        return *engine;
    throw std::invalid_argument("unknown engine '" + std::string(s) +
                                "' (expected " + std::string(kEngineNames) + ")");
}

std::string boolStr(bool b) { return b ? "1" : "0"; }

} // namespace

const std::vector<SessionOptionSpec>& sessionOptionSpecs() {
    static const std::vector<SessionOptionSpec> kSpecs = {
        {
            .name = "depth",
            .tclCommand = "set_depth",
            .tclAlias = "",
            .valueSyntax = "<N>",
            .description = "Set BMC unrolling depth / max k (preserves elaboration)",
            .kind = OptionValueKind::Uint32,
            .get = [](const Session& s) { return std::to_string(s.checkOptions().depth); },
            .set =
                [](Session& s, std::string_view v) {
                    s.setDepth(parseUint32Value(v, "depth", 1, 100000));
                },
        },
        {
            .name = "engine",
            .tclCommand = "set_engine",
            .tclAlias = "",
            .valueSyntax = "<bmc|kinduction|spacer>",
            .description = "Select verification engine",
            .kind = OptionValueKind::Engine,
            .get = [](const Session& s) { return std::string(toString(s.checkOptions().engine)); },
            .set = [](Session& s, std::string_view v) { s.setEngine(parseEngineValue(v)); },
        },
        {
            .name = "coi",
            .tclCommand = "set_coi",
            .tclAlias = "",
            .valueSyntax = "<bool>",
            .description = "Enable/disable Cone-of-Influence pruning",
            .kind = OptionValueKind::Bool,
            .get = [](const Session& s) { return boolStr(s.checkOptions().enableCoi); },
            .set = [](Session& s, std::string_view v) { s.setEnableCoi(parseBoolValue(v, "coi")); },
        },
        {
            .name = "vacuity",
            .tclCommand = "set_vacuity",
            .tclAlias = "",
            .valueSyntax = "<bool>",
            .description = "Enable/disable vacuity & assume sanity checks",
            .kind = OptionValueKind::Bool,
            .get = [](const Session& s) { return boolStr(s.checkOptions().checkVacuity); },
            .set =
                [](Session& s, std::string_view v) {
                    s.setCheckVacuity(parseBoolValue(v, "vacuity"));
                },
        },
        {
            .name = "strict_vacuity",
            .tclCommand = "set_strict_vacuity",
            .tclAlias = "",
            .valueSyntax = "<bool>",
            .description = "Fail prove on inconsistent assumes / vacuous asserts",
            .kind = OptionValueKind::Bool,
            .get = [](const Session& s) { return boolStr(s.checkOptions().strictVacuity); },
            .set =
                [](Session& s, std::string_view v) {
                    s.setStrictVacuity(parseBoolValue(v, "strict_vacuity"));
                },
        },
        {
            .name = "show_monitors",
            .tclCommand = "set_show_monitors",
            .tclAlias = "",
            .valueSyntax = "<bool>",
            .description = "Include internal monitors in traces/VCD",
            .kind = OptionValueKind::Bool,
            .get = [](const Session& s) { return boolStr(s.checkOptions().showMonitors); },
            .set =
                [](Session& s, std::string_view v) {
                    s.setShowMonitors(parseBoolValue(v, "show_monitors"));
                },
        },
        {
            .name = "simple_path",
            .tclCommand = "set_simple_path",
            .tclAlias = "",
            .valueSyntax = "<bool>",
            .description = "Enable/disable simple-path state-distinctness in k-Induction",
            .kind = OptionValueKind::Bool,
            .get = [](const Session& s) { return boolStr(s.checkOptions().simplePath); },
            .set =
                [](Session& s, std::string_view v) {
                    s.setSimplePath(parseBoolValue(v, "simple_path"));
                },
        },
        {
            .name = "timeout_ms",
            .tclCommand = "set_timeout",
            .tclAlias = "set_timeout_ms",
            .valueSyntax = "<ms>",
            .description = "Set per-solver-call timeout in ms (0 = unlimited)",
            .kind = OptionValueKind::Uint32,
            .get = [](const Session& s) { return std::to_string(s.checkOptions().timeoutMs); },
            .set =
                [](Session& s, std::string_view v) {
                    s.setTimeoutMs(parseUint32Value(v, "timeout_ms", 0, 86400000));
                },
        },
        {
            .name = "rlimit",
            .tclCommand = "set_rlimit",
            .tclAlias = "",
            .valueSyntax = "<N>",
            .description = "Set per-solver-call Z3 resource limit (0 = unlimited)",
            .kind = OptionValueKind::Uint64,
            .get = [](const Session& s) { return std::to_string(s.checkOptions().rlimit); },
            .set =
                [](Session& s, std::string_view v) { s.setRlimit(parseUint64Value(v, "rlimit")); },
        },
        {
            .name = "jobs",
            .tclCommand = "set_jobs",
            .tclAlias = "",
            .valueSyntax = "<N>",
            .description = "Set parallel property worker count (0 = auto, 1 = serial)",
            .kind = OptionValueKind::Uint32,
            .get = [](const Session& s) { return std::to_string(s.checkOptions().jobs); },
            .set =
                [](Session& s, std::string_view v) {
                    s.setJobs(parseUint32Value(v, "jobs", 0, 1024));
                },
        },
        {
            .name = "auto_async_reset",
            .tclCommand = "set_auto_async_reset",
            .tclAlias = "",
            .valueSyntax = "<bool>",
            .description = "Auto-infer State::init from structural async reset edges",
            .kind = OptionValueKind::Bool,
            .get = [](const Session& s) { return boolStr(s.convertOptions().autoAsyncReset); },
            .set =
                [](Session& s, std::string_view v) {
                    s.setAutoAsyncReset(parseBoolValue(v, "auto_async_reset"));
                },
        },
        {
            .name = "multiclock",
            .tclCommand = "set_multiclock",
            .tclAlias = "",
            .valueSyntax = "<bool>",
            .description = "Model clocks as signals: multiple/derived clocks and @(sig) events",
            .kind = OptionValueKind::Bool,
            .get = [](const Session& s) { return boolStr(s.convertOptions().multiClock); },
            .set =
                [](Session& s, std::string_view v) {
                    s.setMultiClock(parseBoolValue(v, "multiclock"));
                },
        },
        {
            .name = "max_loop_iterations",
            .tclCommand = "set_max_loop_iterations",
            .tclAlias = "",
            .valueSyntax = "<N>",
            .description = "Set static loop unroll cap during AST conversion",
            .kind = OptionValueKind::Uint32,
            .get =
                [](const Session& s) {
                    return std::to_string(s.convertOptions().maxLoopIterations);
                },
            .set =
                [](Session& s, std::string_view v) {
                    s.setMaxLoopIterations(parseUint32Value(v, "max_loop_iterations", 1, 100000));
                },
        },
        {
            .name = "max_inline_depth",
            .tclCommand = "set_max_inline_depth",
            .tclAlias = "",
            .valueSyntax = "<N>",
            .description = "Set function/resolver call inline depth cap",
            .kind = OptionValueKind::Uint32,
            .get =
                [](const Session& s) { return std::to_string(s.convertOptions().maxInlineDepth); },
            .set =
                [](Session& s, std::string_view v) {
                    s.setMaxInlineDepth(parseUint32Value(v, "max_inline_depth", 1, 1024));
                },
        },
    };
    return kSpecs;
}

const SessionOptionSpec* findSessionOption(std::string_view name) {
    for (const auto& spec : sessionOptionSpecs()) {
        if (spec.name == name)
            return &spec;
    }
    return nullptr;
}

} // namespace formalrnm
