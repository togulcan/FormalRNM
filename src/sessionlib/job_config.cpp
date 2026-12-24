// SPDX-License-Identifier: MIT
#include "job_config.hpp"

#include <toml++/toml.hpp>

#include <array>
#include <charconv>
#include <cmath>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <unordered_set>
#include <vector>

namespace formalrnm {

namespace {

std::string resolvePath(const std::string& raw, const std::filesystem::path& baseDir) {
    if (baseDir.empty() || raw.empty())
        return raw;
    std::filesystem::path p(raw);
    if (p.is_absolute())
        return raw;
    return (baseDir / p).lexically_normal().string();
}

void rejectUnknownKeys(const toml::table& tbl, const std::string& sectionName,
                       const std::unordered_set<std::string_view>& allowed) {
    for (const auto& [k, _] : tbl) {
        if (!allowed.contains(k.str())) {
            throw std::runtime_error("unknown key '" + std::string(k.str()) + "' in [" +
                                     sectionName + "]");
        }
    }
}

bool parseStrictBool(const toml::node& node, const std::string& keyName) {
    const auto* b = node.as_boolean();
    if (!b)
        throw std::runtime_error("'" + keyName + "' must be a boolean");
    return b->get();
}

/// Shortest text that reads back as the same number, and as a real literal: an untyped parameter
/// takes the type of its override, so `2.0` must not turn into the integer `2`.
std::string formatRealParam(double value) {
    if (!std::isfinite(value))
        throw std::runtime_error("parameters in [design.params] must be finite");
    std::array<char, 64> buf{};
    const auto res = std::to_chars(buf.data(), buf.data() + buf.size(), value);
    std::string text(buf.data(), res.ptr);
    if (text.find_first_of(".e") == std::string::npos)
        text += ".0";
    return text;
}

std::vector<std::string> parseStringArray(const toml::node& node, const std::string& keyName) {
    const auto* arr = node.as_array();
    if (!arr)
        throw std::runtime_error("'" + keyName + "' must be an array of strings");
    std::vector<std::string> out;
    out.reserve(arr->size());
    for (const auto& elem : *arr) {
        auto s = elem.value<std::string>();
        if (!s)
            throw std::runtime_error("every entry in '" + keyName + "' must be a string");
        out.push_back(*s);
    }
    return out;
}

void parseDesignSection(const toml::table& designTbl, const std::filesystem::path& baseDir,
                        FrontendOptions& out, ConvertOptions& convOut) {
    rejectUnknownKeys(designTbl, "design",
                      {"files", "top", "defines", "include_dirs", "params", "reset",
                       "reset_active_low", "auto_async_reset", "multiclock", "max_loop_iterations",
                       "max_inline_depth"});

    if (const auto* filesNode = designTbl.get("files")) {
        for (auto& f : parseStringArray(*filesNode, "design.files"))
            out.files.push_back(resolvePath(f, baseDir));
    }
    if (out.files.empty())
        throw std::runtime_error("'design.files' must contain at least one SystemVerilog file");

    if (const auto* topNode = designTbl.get("top")) {
        auto s = topNode->value<std::string>();
        if (!s || s->empty())
            throw std::runtime_error("'design.top' must be a non-empty string");
        out.top = *s;
    }

    if (const auto* defNode = designTbl.get("defines"))
        out.defines = parseStringArray(*defNode, "design.defines");

    if (const auto* incNode = designTbl.get("include_dirs")) {
        for (auto& dir : parseStringArray(*incNode, "design.include_dirs"))
            out.includeDirs.push_back(resolvePath(dir, baseDir));
    }

    if (const auto* paramsNode = designTbl.get("params")) {
        const auto* paramsTbl = paramsNode->as_table();
        if (!paramsTbl)
            throw std::runtime_error("'design.params' must be a table of parameter overrides");
        for (const auto& [k, v] : *paramsTbl) {
            if (auto s = v.value<std::string>()) {
                out.params[std::string(k.str())] = *s;
            } else if (const auto* i = v.as_integer()) {
                out.params[std::string(k.str())] = std::to_string(i->get());
            } else if (const auto* d = v.as_floating_point()) {
                out.params[std::string(k.str())] = formatRealParam(d->get());
            } else {
                throw std::runtime_error("parameter '" + std::string(k.str()) +
                                         "' in [design.params] must be a string, int, or float");
            }
        }
    }

    if (const auto* autoRstNode = designTbl.get("auto_async_reset"))
        convOut.autoAsyncReset = parseStrictBool(*autoRstNode, "design.auto_async_reset");

    if (const auto* mcNode = designTbl.get("multiclock"))
        convOut.multiClock = parseStrictBool(*mcNode, "design.multiclock");

    if (const auto* rstNode = designTbl.get("reset")) {
        auto s = rstNode->value<std::string>();
        if (!s || s->empty())
            throw std::runtime_error("'design.reset' must be a non-empty signal name");
        if (*s == "none") {
            if (designTbl.get("reset_active_low")) {
                throw std::runtime_error(
                    "'design.reset_active_low' cannot be combined with design.reset = \"none\"");
            }
            convOut.reset.reset();
            convOut.autoAsyncReset = false;
        } else {
            bool activeLow = true;
            std::string sig = *s;
            if (!sig.empty() && sig[0] == '!') {
                sig.erase(sig.begin());
                activeLow = true;
                if (sig.empty())
                    throw std::runtime_error("'design.reset' must name a signal after '!'");
            }
            if (const auto* polNode = designTbl.get("reset_active_low"))
                activeLow = parseStrictBool(*polNode, "design.reset_active_low");
            convOut.reset = ResetConfig{.signal = std::move(sig), .activeLow = activeLow};
        }
    } else if (designTbl.get("reset_active_low")) {
        throw std::runtime_error("'design.reset_active_low' requires 'design.reset' to be set");
    }

    if (const auto* loopNode = designTbl.get("max_loop_iterations")) {
        auto v = loopNode->value<int64_t>();
        if (!v || *v <= 0 || *v > 100000)
            throw std::runtime_error("'design.max_loop_iterations' must be a positive integer");
        convOut.maxLoopIterations = static_cast<uint32_t>(*v);
    }

    if (const auto* inlNode = designTbl.get("max_inline_depth")) {
        auto v = inlNode->value<int64_t>();
        if (!v || *v <= 0 || *v > 1024)
            throw std::runtime_error("'design.max_inline_depth' must be a positive integer");
        convOut.maxInlineDepth = static_cast<uint32_t>(*v);
    }
}

void parseCheckSection(const toml::table& tbl, const std::string& secName, CheckOptions& out) {
    rejectUnknownKeys(tbl, secName,
                      {"depth", "property", "show_monitors", "engine", "coi", "vacuity",
                       "strict_vacuity", "simple_path", "timeout_ms", "rlimit", "jobs"});

    if (const auto* depthNode = tbl.get("depth")) {
        auto v = depthNode->value<int64_t>();
        if (!v || *v <= 0 || *v > 100000)
            throw std::runtime_error("'" + secName + ".depth' must be a positive integer");
        out.depth = static_cast<uint32_t>(*v);
    }

    if (const auto* propNode = tbl.get("property")) {
        auto s = propNode->value<std::string>();
        if (!s || s->empty())
            throw std::runtime_error("'" + secName + ".property' must be a non-empty string");
        out.property = *s;
    }

    if (const auto* monNode = tbl.get("show_monitors"))
        out.showMonitors = parseStrictBool(*monNode, secName + ".show_monitors");

    if (const auto* engNode = tbl.get("engine")) {
        auto s = engNode->value<std::string>();
        if (!s)
            throw std::runtime_error("'" + secName + ".engine' must be a string");
        if (auto engine = engineFromString(*s))
            out.engine = *engine;
        else
            throw std::runtime_error("unknown '" + secName + ".engine': '" + *s +
                                     "' (expected " + std::string(kEngineNames) + ")");
    }

    if (const auto* coiNode = tbl.get("coi"))
        out.enableCoi = parseStrictBool(*coiNode, secName + ".coi");

    if (const auto* vacNode = tbl.get("vacuity"))
        out.checkVacuity = parseStrictBool(*vacNode, secName + ".vacuity");

    if (const auto* svacNode = tbl.get("strict_vacuity"))
        out.strictVacuity = parseStrictBool(*svacNode, secName + ".strict_vacuity");

    if (const auto* spNode = tbl.get("simple_path"))
        out.simplePath = parseStrictBool(*spNode, secName + ".simple_path");

    if (const auto* toNode = tbl.get("timeout_ms")) {
        auto v = toNode->value<int64_t>();
        if (!v || *v < 0 || *v > 86400000)
            throw std::runtime_error("'" + secName + ".timeout_ms' must be a non-negative integer");
        out.timeoutMs = static_cast<uint32_t>(*v);
    }

    if (const auto* rlNode = tbl.get("rlimit")) {
        auto v = rlNode->value<int64_t>();
        if (!v || *v < 0)
            throw std::runtime_error("'" + secName + ".rlimit' must be a non-negative integer");
        out.rlimit = static_cast<uint64_t>(*v);
    }

    if (const auto* jobsNode = tbl.get("jobs")) {
        auto v = jobsNode->value<int64_t>();
        if (!v || *v < 0 || *v > 1024)
            throw std::runtime_error("'" + secName + ".jobs' must be an integer in [0, 1024]");
        out.jobs = static_cast<uint32_t>(*v);
    }
}

void parseOutputSection(const toml::table& outTbl, const std::filesystem::path& baseDir,
                        JobConfig& job) {
    rejectUnknownKeys(outTbl, "output", {"vcd", "dump_ir"});

    if (const auto* vcdNode = outTbl.get("vcd")) {
        auto s = vcdNode->value<std::string>();
        if (!s || s->empty())
            throw std::runtime_error("'output.vcd' must be a non-empty string");
        job.vcdPath = resolvePath(*s, baseDir);
    }

    if (const auto* dumpNode = outTbl.get("dump_ir"))
        job.dumpIr = parseStrictBool(*dumpNode, "output.dump_ir");
}

} // namespace

JobConfig JobConfigLoader::parseToml(std::string_view tomlText,
                                     const std::filesystem::path& baseDir) {
    toml::table root;
    try {
        root = toml::parse(tomlText);
    } catch (const toml::parse_error& err) {
        throw std::runtime_error(std::string("TOML parse error: ") + std::string(err.description()));
    }

    static const std::unordered_set<std::string_view> allowedTop{"design", "check", "bmc",
                                                                 "output"};
    for (const auto& [k, _] : root) {
        if (!allowedTop.contains(k.str()))
            throw std::runtime_error("unknown top-level section [" + std::string(k.str()) + "]");
    }

    if (root.get("check") && root.get("bmc"))
        throw std::runtime_error("job config cannot define both [check] and [bmc] sections");

    JobConfig job;

    const auto* designTbl = root["design"].as_table();
    if (!designTbl)
        throw std::runtime_error("job config must contain a [design] table");
    parseDesignSection(*designTbl, baseDir, job.frontend, job.convert);

    if (const auto* checkNode = root.get("check")) {
        const auto* checkTbl = checkNode->as_table();
        if (!checkTbl)
            throw std::runtime_error("'check' must be a table");
        parseCheckSection(*checkTbl, "check", job.check);
    } else if (const auto* bmcNode = root.get("bmc")) {
        const auto* bmcTbl = bmcNode->as_table();
        if (!bmcTbl)
            throw std::runtime_error("'bmc' must be a table");
        parseCheckSection(*bmcTbl, "bmc", job.check);
    }

    if (const auto* outNode = root.get("output")) {
        const auto* outTbl = outNode->as_table();
        if (!outTbl)
            throw std::runtime_error("'output' must be a table");
        parseOutputSection(*outTbl, baseDir, job);
    }

    return job;
}

JobConfig JobConfigLoader::loadFile(const std::string& path) {
    std::ifstream is(path);
    if (!is)
        throw std::runtime_error("unable to open job file: " + path);
    std::ostringstream ss;
    ss << is.rdbuf();
    std::filesystem::path baseDir = std::filesystem::path(path).parent_path();
    return parseToml(ss.str(), baseDir);
}

JobConfig parseJobToml(std::string_view tomlText, const std::filesystem::path& baseDir) {
    return JobConfigLoader::parseToml(tomlText, baseDir);
}

JobConfig loadJobFile(const std::string& path) {
    return JobConfigLoader::loadFile(path);
}

} // namespace formalrnm
