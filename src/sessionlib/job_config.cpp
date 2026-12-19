// SPDX-License-Identifier: MIT
#include "job_config.hpp"

#include <toml++/toml.hpp>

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
                        FrontendOptions& out) {
    rejectUnknownKeys(designTbl, "design", {"files", "top", "defines", "include_dirs", "params"});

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
            } else if (auto i = v.value<int64_t>()) {
                out.params[std::string(k.str())] = std::to_string(*i);
            } else if (auto d = v.value<double>()) {
                std::ostringstream oss;
                oss << *d;
                out.params[std::string(k.str())] = oss.str();
            } else {
                throw std::runtime_error("parameter '" + std::string(k.str()) +
                                         "' in [design.params] must be a string, int, or float");
            }
        }
    }
}

void parseBmcSection(const toml::table& bmcTbl, BmcOptions& out) {
    rejectUnknownKeys(bmcTbl, "bmc",
                      {"depth", "property", "show_monitors", "engine", "coi", "vacuity",
                       "strict_vacuity"});

    if (const auto* depthNode = bmcTbl.get("depth")) {
        auto v = depthNode->value<int64_t>();
        if (!v || *v <= 0 || *v > 100000)
            throw std::runtime_error("'bmc.depth' must be a positive integer");
        out.depth = static_cast<uint32_t>(*v);
    }

    if (const auto* propNode = bmcTbl.get("property")) {
        auto s = propNode->value<std::string>();
        if (!s || s->empty())
            throw std::runtime_error("'bmc.property' must be a non-empty string");
        out.property = *s;
    }

    if (const auto* monNode = bmcTbl.get("show_monitors"))
        out.showMonitors = parseStrictBool(*monNode, "bmc.show_monitors");

    if (const auto* engNode = bmcTbl.get("engine")) {
        auto s = engNode->value<std::string>();
        if (!s)
            throw std::runtime_error("'bmc.engine' must be a string");
        if (*s == "bmc")
            out.engine = Engine::Bmc;
        else if (*s == "kinduction" || *s == "k-induction" || *s == "ind")
            out.engine = Engine::KInduction;
        else
            throw std::runtime_error("unknown 'bmc.engine': '" + *s +
                                     "' (expected 'bmc' or 'kinduction')");
    }

    if (const auto* coiNode = bmcTbl.get("coi"))
        out.enableCoi = parseStrictBool(*coiNode, "bmc.coi");

    if (const auto* vacNode = bmcTbl.get("vacuity"))
        out.checkVacuity = parseStrictBool(*vacNode, "bmc.vacuity");

    if (const auto* svacNode = bmcTbl.get("strict_vacuity"))
        out.strictVacuity = parseStrictBool(*svacNode, "bmc.strict_vacuity");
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

    static const std::unordered_set<std::string_view> allowedTop{"design", "bmc", "output"};
    for (const auto& [k, _] : root) {
        if (!allowedTop.contains(k.str()))
            throw std::runtime_error("unknown top-level section [" + std::string(k.str()) + "]");
    }

    JobConfig job;

    const auto* designTbl = root["design"].as_table();
    if (!designTbl)
        throw std::runtime_error("job config must contain a [design] table");
    parseDesignSection(*designTbl, baseDir, job.frontend);

    if (const auto* bmcNode = root.get("bmc")) {
        const auto* bmcTbl = bmcNode->as_table();
        if (!bmcTbl)
            throw std::runtime_error("'bmc' must be a table");
        parseBmcSection(*bmcTbl, job.bmc);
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
