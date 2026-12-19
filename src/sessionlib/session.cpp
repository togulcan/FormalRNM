// SPDX-License-Identifier: MIT
#include "session.hpp"

#include "vcd.hpp"

#include <toml++/toml.hpp>

#include <fstream>
#include <sstream>
#include <stdexcept>
#include <unordered_set>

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

} // namespace

JobConfig parseJobToml(std::string_view tomlText, const std::filesystem::path& baseDir) {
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

    // --- [design] (required) ------------------------------------------------
    const auto* designTbl = root["design"].as_table();
    if (!designTbl)
        throw std::runtime_error("job config must contain a [design] table");
    rejectUnknownKeys(*designTbl, "design", {"files", "top", "defines", "include_dirs", "params"});

    if (const auto* filesNode = designTbl->get("files")) {
        auto files = parseStringArray(*filesNode, "design.files");
        for (auto& f : files)
            job.frontend.files.push_back(resolvePath(f, baseDir));
    }
    if (job.frontend.files.empty())
        throw std::runtime_error("'design.files' must contain at least one SystemVerilog file");

    if (const auto* topNode = designTbl->get("top")) {
        auto s = topNode->value<std::string>();
        if (!s || s->empty())
            throw std::runtime_error("'design.top' must be a non-empty string");
        job.frontend.top = *s;
    }

    if (const auto* defNode = designTbl->get("defines"))
        job.frontend.defines = parseStringArray(*defNode, "design.defines");

    if (const auto* incNode = designTbl->get("include_dirs")) {
        for (auto& dir : parseStringArray(*incNode, "design.include_dirs"))
            job.frontend.includeDirs.push_back(resolvePath(dir, baseDir));
    }

    if (const auto* paramsNode = designTbl->get("params")) {
        const auto* paramsTbl = paramsNode->as_table();
        if (!paramsTbl)
            throw std::runtime_error("'design.params' must be a table of parameter overrides");
        for (const auto& [k, v] : *paramsTbl) {
            if (auto s = v.value<std::string>()) {
                job.frontend.params[std::string(k.str())] = *s;
            } else if (auto i = v.value<int64_t>()) {
                job.frontend.params[std::string(k.str())] = std::to_string(*i);
            } else if (auto d = v.value<double>()) {
                std::ostringstream oss;
                oss << *d;
                job.frontend.params[std::string(k.str())] = oss.str();
            } else {
                throw std::runtime_error("parameter '" + std::string(k.str()) +
                                         "' in [design.params] must be a string, int, or float");
            }
        }
    }

    // --- [bmc] (optional) ---------------------------------------------------
    if (const auto* bmcNode = root.get("bmc")) {
        const auto* bmcTbl = bmcNode->as_table();
        if (!bmcTbl)
            throw std::runtime_error("'bmc' must be a table");
        rejectUnknownKeys(*bmcTbl, "bmc",
                          {"depth", "property", "show_monitors", "engine", "coi"});

        if (const auto* depthNode = bmcTbl->get("depth")) {
            auto v = depthNode->value<int64_t>();
            if (!v || *v <= 0 || *v > 100000)
                throw std::runtime_error("'bmc.depth' must be a positive integer");
            job.bmc.depth = static_cast<uint32_t>(*v);
        }

        if (const auto* propNode = bmcTbl->get("property")) {
            auto s = propNode->value<std::string>();
            if (!s || s->empty())
                throw std::runtime_error("'bmc.property' must be a non-empty string");
            job.bmc.property = *s;
        }

        if (const auto* monNode = bmcTbl->get("show_monitors")) {
            auto b = monNode->value<bool>();
            if (!b)
                throw std::runtime_error("'bmc.show_monitors' must be a boolean");
            job.bmc.showMonitors = *b;
        }

        if (const auto* engNode = bmcTbl->get("engine")) {
            auto s = engNode->value<std::string>();
            if (!s)
                throw std::runtime_error("'bmc.engine' must be a string");
            if (*s == "bmc")
                job.bmc.engine = Engine::Bmc;
            else if (*s == "kinduction" || *s == "k-induction" || *s == "ind")
                job.bmc.engine = Engine::KInduction;
            else
                throw std::runtime_error("unknown 'bmc.engine': '" + *s +
                                         "' (expected 'bmc' or 'kinduction')");
        }

        if (const auto* coiNode = bmcTbl->get("coi")) {
            auto b = coiNode->value<bool>();
            if (!b)
                throw std::runtime_error("'bmc.coi' must be a boolean");
            job.bmc.enableCoi = *b;
        }
    }

    // --- [output] (optional) ------------------------------------------------
    if (const auto* outNode = root.get("output")) {
        const auto* outTbl = outNode->as_table();
        if (!outTbl)
            throw std::runtime_error("'output' must be a table");
        rejectUnknownKeys(*outTbl, "output", {"vcd", "dump_ir"});

        if (const auto* vcdNode = outTbl->get("vcd")) {
            auto s = vcdNode->value<std::string>();
            if (!s || s->empty())
                throw std::runtime_error("'output.vcd' must be a non-empty string");
            job.vcdPath = resolvePath(*s, baseDir);
        }

        if (const auto* dumpNode = outTbl->get("dump_ir")) {
            auto b = dumpNode->value<bool>();
            if (!b)
                throw std::runtime_error("'output.dump_ir' must be a boolean");
            job.dumpIr = *b;
        }
    }

    return job;
}

JobConfig loadJobFile(const std::string& path) {
    std::ifstream is(path);
    if (!is)
        throw std::runtime_error("unable to open job file: " + path);
    std::ostringstream ss;
    ss << is.rdbuf();
    std::filesystem::path baseDir = std::filesystem::path(path).parent_path();
    return parseJobToml(ss.str(), baseDir);
}

// ---------------------------------------------------------------------------
// Session
// ---------------------------------------------------------------------------

void Session::invalidateElaboration() {
    design_.reset();
    ts_.reset();
    report_.reset();
    diagnostics_.clear();
    state_ = State::Empty;
}

void Session::invalidateProof() {
    report_.reset();
    if (state_ == State::Proved)
        state_ = State::Lowered;
}

Session& Session::read(std::string file) {
    invalidateElaboration();
    frontend_.files.push_back(std::move(file));
    return *this;
}

Session& Session::readFiles(std::vector<std::string> files) {
    invalidateElaboration();
    for (auto& f : files)
        frontend_.files.push_back(std::move(f));
    return *this;
}

Session& Session::addDefine(std::string define) {
    invalidateElaboration();
    frontend_.defines.push_back(std::move(define));
    return *this;
}

Session& Session::addIncludeDir(std::string dir) {
    invalidateElaboration();
    frontend_.includeDirs.push_back(std::move(dir));
    return *this;
}

Session& Session::setParam(std::string name, std::string value) {
    if (name.empty() || value.empty())
        throw std::invalid_argument("parameter name and value must be non-empty");
    invalidateElaboration();
    frontend_.params[std::move(name)] = std::move(value);
    return *this;
}

Session& Session::clearParams() {
    invalidateElaboration();
    frontend_.params.clear();
    return *this;
}

Session& Session::setTop(std::string topModule) {
    invalidateElaboration();
    frontend_.top = std::move(topModule);
    return *this;
}

Session& Session::clearTop() {
    invalidateElaboration();
    frontend_.top.reset();
    return *this;
}

Session& Session::applyJob(const JobConfig& job) {
    reset();
    frontend_ = job.frontend;
    bmc_ = job.bmc;
    return *this;
}

bool Session::elaborate() {
    invalidateElaboration();
    auto res = formalrnm::elaborate(frontend_);
    diagnostics_ = std::move(res.diagnostics);
    if (!res.ok())
        return false;
    design_ = std::move(res.design);
    state_ = State::Elaborated;
    return true;
}

const ir::TransitionSystem& Session::lower() {
    if (state_ >= State::Lowered && ts_)
        return *ts_;

    if (state_ < State::Elaborated) {
        if (!elaborate())
            throw std::runtime_error("elaboration failed:\n" + diagnostics_);
    }

    ts_ = formalrnm::lower(*design_);
    report_.reset();
    state_ = State::Lowered;
    return *ts_;
}

Session& Session::setDepth(uint32_t depth) {
    bmc_.depth = depth;
    invalidateProof();
    return *this;
}

Session& Session::setEngine(Engine engine) {
    bmc_.engine = engine;
    invalidateProof();
    return *this;
}

Session& Session::setEnableCoi(bool enable) {
    bmc_.enableCoi = enable;
    invalidateProof();
    return *this;
}

Session& Session::selectProperty(std::string propertyName) {
    bmc_.property = std::move(propertyName);
    invalidateProof();
    return *this;
}

Session& Session::clearPropertySelection() {
    bmc_.property.reset();
    invalidateProof();
    return *this;
}

Session& Session::setShowMonitors(bool show) {
    bmc_.showMonitors = show;
    return *this;
}

const BmcReport& Session::prove() {
    if (state_ < State::Lowered)
        lower();
    report_ = formalrnm::check(*ts_, bmc_);
    state_ = State::Proved;
    return *report_;
}

bool Session::writeVcd(const std::string& path,
                       const std::optional<std::string>& propertyName) const {
    if (!ts_ || !report_)
        throw std::logic_error("cannot write VCD before prove() has run");

    for (const auto& res : report_->results) {
        if (propertyName && res.name != *propertyName)
            continue;
        if (res.cex.has_value()) {
            formalrnm::writeVcdFile(path, *ts_, *res.cex, bmc_.showMonitors);
            return true;
        }
    }
    return false;
}

void Session::reset() {
    frontend_ = {};
    bmc_ = {};
    invalidateElaboration();
}

} // namespace formalrnm
