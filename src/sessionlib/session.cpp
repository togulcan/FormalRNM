// SPDX-License-Identifier: MIT
#include "session.hpp"

#include "model_checker.hpp"
#include "vcd.hpp"

#include <stdexcept>
#include <utility>

namespace formalrnm {

void Session::invalidateElaboration() {
    design_.reset();
    ts_.reset();
    report_.reset();
    diagnostics_.clear();
    state_ = State::Empty;
}

void Session::invalidateConversion() {
    ts_.reset();
    report_.reset();
    if (state_ >= State::Converted)
        state_ = State::Elaborated;
}

void Session::invalidateProof() {
    report_.reset();
    if (state_ == State::Proved)
        state_ = State::Converted;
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
    convert_ = job.convert;
    check_ = job.check;
    return *this;
}

bool Session::elaborate() {
    invalidateElaboration();
    auto res = FrontendDriver(frontend_).elaborate();
    diagnostics_ = std::move(res.diagnostics);
    if (!res.ok())
        return false;
    design_ = std::move(res.design);
    state_ = State::Elaborated;
    return true;
}

const ir::TransitionSystem& Session::convert() {
    if (state_ >= State::Converted && ts_)
        return *ts_;

    if (state_ < State::Elaborated) {
        if (!elaborate())
            throw std::runtime_error("elaboration failed:\n" + diagnostics_);
    }

    ts_ = AstConverter(*design_, convert_).convert();
    report_.reset();
    state_ = State::Converted;
    return *ts_;
}

Session& Session::setReset(std::string signal, bool activeLow) {
    if (signal.empty())
        throw std::invalid_argument("reset signal name must be non-empty");
    if (signal[0] == '!') {
        signal.erase(signal.begin());
        if (signal.empty())
            throw std::invalid_argument("reset signal name must be non-empty after '!'");
    }
    convert_.reset = ResetConfig{.signal = std::move(signal), .activeLow = activeLow};
    invalidateConversion();
    return *this;
}

Session& Session::clearReset() {
    convert_.reset.reset();
    convert_.autoAsyncReset = true;
    invalidateConversion();
    return *this;
}

Session& Session::disableReset() {
    convert_.reset.reset();
    convert_.autoAsyncReset = false;
    invalidateConversion();
    return *this;
}

Session& Session::setAutoAsyncReset(bool enable) {
    convert_.autoAsyncReset = enable;
    invalidateConversion();
    return *this;
}

Session& Session::setMultiClock(bool enable) {
    convert_.multiClock = enable;
    invalidateConversion();
    return *this;
}

Session& Session::setMaxLoopIterations(uint32_t limit) {
    if (limit == 0)
        throw std::invalid_argument("max_loop_iterations must be positive");
    convert_.maxLoopIterations = limit;
    invalidateConversion();
    return *this;
}

Session& Session::setMaxInlineDepth(uint32_t depth) {
    if (depth == 0)
        throw std::invalid_argument("max_inline_depth must be positive");
    convert_.maxInlineDepth = depth;
    invalidateConversion();
    return *this;
}

Session& Session::setDepth(uint32_t depth) {
    check_.depth = depth;
    invalidateProof();
    return *this;
}

Session& Session::setEngine(Engine engine) {
    check_.engine = engine;
    invalidateProof();
    return *this;
}

Session& Session::setEnableCoi(bool enable) {
    check_.enableCoi = enable;
    invalidateProof();
    return *this;
}

Session& Session::setCheckVacuity(bool enable) {
    check_.checkVacuity = enable;
    invalidateProof();
    return *this;
}

Session& Session::setStrictVacuity(bool enable) {
    check_.strictVacuity = enable;
    invalidateProof();
    return *this;
}

Session& Session::setSimplePath(bool enable) {
    check_.simplePath = enable;
    invalidateProof();
    return *this;
}

Session& Session::setTimeoutMs(uint32_t timeoutMs) {
    check_.timeoutMs = timeoutMs;
    invalidateProof();
    return *this;
}

Session& Session::setRlimit(uint64_t rlimit) {
    check_.rlimit = rlimit;
    invalidateProof();
    return *this;
}

Session& Session::setJobs(uint32_t jobs) {
    check_.jobs = jobs;
    invalidateProof();
    return *this;
}

Session& Session::selectProperty(std::string propertyName) {
    check_.property = std::move(propertyName);
    invalidateProof();
    return *this;
}

Session& Session::clearPropertySelection() {
    check_.property.reset();
    invalidateProof();
    return *this;
}

Session& Session::setShowMonitors(bool show) {
    check_.showMonitors = show;
    return *this;
}

Session& Session::setOption(std::string_view name, std::string_view value) {
    const auto* spec = findSessionOption(name);
    if (!spec)
        throw std::invalid_argument("unknown session option: '" + std::string(name) + "'");
    spec->set(*this, value);
    return *this;
}

std::string Session::getOption(std::string_view name) const {
    const auto* spec = findSessionOption(name);
    if (!spec)
        throw std::invalid_argument("unknown session option: '" + std::string(name) + "'");
    return spec->get(*this);
}

const CheckReport& Session::prove() {
    if (state_ < State::Converted)
        convert();
    report_ = ModelChecker::create(check_.engine)->check(*ts_, check_);
    state_ = State::Proved;
    return *report_;
}

std::optional<uint32_t> Session::checkAssumptions() {
    if (state_ < State::Converted)
        convert();
    return VacuityChecker(*ts_).checkAssumptions(check_.depth, check_.enableCoi, check_.timeoutMs,
                                                 check_.rlimit);
}

VacuityReport Session::checkVacuity() {
    if (state_ < State::Converted)
        convert();
    return VacuityChecker(*ts_).check(check_);
}

bool Session::writeVcd(const std::string& path,
                       const std::optional<std::string>& propertyName) const {
    if (!ts_ || !report_)
        throw std::logic_error("cannot write VCD before prove() has run");

    VcdWriter writer(*ts_, check_.showMonitors);
    std::vector<const PropertyResult*> candidates;
    for (const auto& res : report_->results)
        candidates.push_back(&res);
    if (propertyName) {
        candidates = ir::selectByPropertyName(candidates, *propertyName,
                                              [](const PropertyResult* r) { return r->name; });
    }
    for (const auto* res : candidates) {
        if (res->cex.has_value()) {
            writer.writeFile(path, *res->cex);
            return true;
        }
    }
    return false;
}

std::string Session::exportSmt(SmtFormat format, const std::optional<std::string>& propertyName,
                               const std::optional<SmtExportOptions>& overrideOptions) {
    if (state_ < State::Converted)
        convert();
    SmtExportOptions opts;
    if (overrideOptions) {
        opts = *overrideOptions;
    } else {
        opts.format = format;
        opts.depth = check_.depth;
        opts.enableCoi = check_.enableCoi;
        opts.property = propertyName ? propertyName : check_.property;
    }
    return SmtExporter(*ts_).exportString(opts);
}

void Session::writeSmt(const std::string& path, SmtFormat format,
                       const std::optional<std::string>& propertyName,
                       const std::optional<SmtExportOptions>& overrideOptions) {
    if (state_ < State::Converted)
        convert();
    SmtExportOptions opts;
    if (overrideOptions) {
        opts = *overrideOptions;
    } else {
        opts.format = format;
        opts.depth = check_.depth;
        opts.enableCoi = check_.enableCoi;
        opts.property = propertyName ? propertyName : check_.property;
    }
    SmtExporter(*ts_).writeFile(path, opts);
}

void Session::reset() {
    frontend_ = {};
    convert_ = {};
    check_ = {};
    invalidateElaboration();
}

} // namespace formalrnm
