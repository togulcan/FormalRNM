// SPDX-License-Identifier: MIT
#include "session.hpp"

#include "float_replay.hpp"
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

FrontendOptions& Session::editFrontend() {
    invalidateElaboration();
    return config_.frontend;
}

ConvertOptions& Session::editConvert() {
    invalidateConversion();
    return config_.convert;
}

CheckOptions& Session::editCheck() {
    invalidateProof();
    return config_.check;
}

Session& Session::read(std::string file) {
    editFrontend().files.push_back(std::move(file));
    return *this;
}

Session& Session::readFiles(std::vector<std::string> files) {
    auto& staged = editFrontend().files;
    for (auto& f : files)
        staged.push_back(std::move(f));
    return *this;
}

Session& Session::addDefine(std::string define) {
    editFrontend().defines.push_back(std::move(define));
    return *this;
}

Session& Session::addIncludeDir(std::string dir) {
    editFrontend().includeDirs.push_back(std::move(dir));
    return *this;
}

Session& Session::setParam(std::string name, std::string value) {
    if (name.empty() || value.empty())
        throw std::invalid_argument("parameter name and value must be non-empty");
    editFrontend().params[std::move(name)] = std::move(value);
    return *this;
}

Session& Session::clearParams() {
    editFrontend().params.clear();
    return *this;
}

Session& Session::setTop(std::string topModule) {
    editFrontend().top = std::move(topModule);
    return *this;
}

Session& Session::clearTop() {
    editFrontend().top.reset();
    return *this;
}

Session& Session::applyJob(const JobConfig& job) {
    reset();
    config_ = job;
    return *this;
}

bool Session::elaborate() {
    invalidateElaboration();
    auto res = FrontendDriver(config_.frontend).elaborate();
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

    ts_ = AstConverter(*design_, config_.convert).convert();
    report_.reset();
    state_ = State::Converted;
    return *ts_;
}

void Session::ensureConverted() {
    if (state_ < State::Converted)
        convert();
}

Session& Session::setReset(std::string signal, bool activeLow) {
    if (signal.starts_with('!')) {
        signal.erase(signal.begin());
        if (signal.empty())
            throw std::invalid_argument("reset signal name must be non-empty after '!'");
    }
    if (signal.empty())
        throw std::invalid_argument("reset signal name must be non-empty");
    editConvert().reset = ResetConfig{.signal = std::move(signal), .activeLow = activeLow};
    return *this;
}

Session& Session::clearReset() {
    editConvert().reset.reset();
    editConvert().autoAsyncReset = true;
    return *this;
}

Session& Session::disableReset() {
    editConvert().reset.reset();
    editConvert().autoAsyncReset = false;
    return *this;
}

Session& Session::setAutoAsyncReset(bool enable) {
    editConvert().autoAsyncReset = enable;
    return *this;
}

Session& Session::setMultiClock(bool enable) {
    editConvert().multiClock = enable;
    return *this;
}

Session& Session::setMaxLoopIterations(uint32_t limit) {
    if (limit == 0)
        throw std::invalid_argument("max_loop_iterations must be positive");
    editConvert().maxLoopIterations = limit;
    return *this;
}

Session& Session::setMaxInlineDepth(uint32_t depth) {
    if (depth == 0)
        throw std::invalid_argument("max_inline_depth must be positive");
    editConvert().maxInlineDepth = depth;
    return *this;
}

Session& Session::setDepth(uint32_t depth) {
    editCheck().depth = depth;
    return *this;
}

Session& Session::setEngine(Engine engine) {
    editCheck().engine = engine;
    return *this;
}

Session& Session::setEnableCoi(bool enable) {
    editCheck().enableCoi = enable;
    return *this;
}

Session& Session::setCheckVacuity(bool enable) {
    editCheck().checkVacuity = enable;
    return *this;
}

Session& Session::setStrictVacuity(bool enable) {
    editCheck().strictVacuity = enable;
    return *this;
}

Session& Session::setSimplePath(bool enable) {
    editCheck().simplePath = enable;
    return *this;
}

Session& Session::setTimeoutMs(uint32_t timeoutMs) {
    editCheck().timeoutMs = timeoutMs;
    return *this;
}

Session& Session::setRlimit(uint64_t rlimit) {
    editCheck().rlimit = rlimit;
    return *this;
}

Session& Session::setJobs(uint32_t jobs) {
    editCheck().jobs = jobs;
    return *this;
}

Session& Session::selectProperty(std::string propertyName) {
    editCheck().property = std::move(propertyName);
    return *this;
}

Session& Session::clearPropertySelection() {
    editCheck().property.reset();
    return *this;
}

Session& Session::setShowTrace(bool show) {
    config_.check.showTrace = show; // presentation only: results stay valid
    return *this;
}

Session& Session::setShowMonitors(bool show) {
    config_.check.showMonitors = show; // presentation only: results stay valid
    return *this;
}

Session& Session::setOption(std::string_view name, std::string_view value) {
    const OptionSpec& spec = requireOption(name);
    spec.set(config_, value);
    if (spec.affectsConversion())
        invalidateConversion();
    else if (spec.name != "show_trace" && spec.name != "show_monitors") // presentation only
        invalidateProof();
    return *this;
}

std::string Session::getOption(std::string_view name) const {
    return requireOption(name).get(config_);
}

const CheckReport& Session::prove() {
    ensureConverted();
    report_ = check(*ts_, config_.check);
    replayTraces();
    state_ = State::Proved;
    return *report_;
}

void Session::replayTraces() {
    if (!needsFloatReplay(*ts_, *report_))
        return;
    try {
        const auto source = AstConverter(*design_, config_.convert).convertForReplay();
        FloatReplayer(source, *ts_).annotate(*report_);
    } catch (const ConvertError& err) {
        // For example a loop over reals that rounding makes longer than the limit.
        report_->warnings.push_back(
            std::string("traces were not replayed with floating-point numbers: ") + err.what());
    }
}

ConsistencyChecker::Outcome Session::checkAssumptions() {
    ensureConverted();
    return ConsistencyChecker(*ts_).checkAssumptions(config_.check);
}

VacuityReport Session::checkVacuity() {
    ensureConverted();
    return VacuityChecker(*ts_).check(config_.check);
}

bool Session::writeVcd(const std::string& path,
                       const std::optional<std::string>& propertyName) const {
    if (!ts_ || !report_)
        throw std::logic_error("cannot write VCD before prove() has run");

    VcdWriter writer(*ts_, config_.check.showMonitors);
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

SmtExportOptions Session::exportOptions() const {
    SmtExportOptions options;
    options.depth = config_.check.depth;
    options.enableCoi = config_.check.enableCoi;
    options.property = config_.check.property;
    return options;
}

std::string Session::exportSmt(const SmtExportOptions& options) {
    ensureConverted();
    return SmtExporter(*ts_).exportString(options);
}

void Session::writeSmt(const std::string& path, const SmtExportOptions& options) {
    ensureConverted();
    SmtExporter(*ts_).writeFile(path, options);
}

void Session::reset() {
    config_ = {};
    invalidateElaboration();
}

} // namespace formalrnm
