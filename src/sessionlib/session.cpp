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
    bmc_ = job.bmc;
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

    ts_ = AstConverter(*design_).convert();
    report_.reset();
    state_ = State::Converted;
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

Session& Session::setCheckVacuity(bool enable) {
    bmc_.checkVacuity = enable;
    invalidateProof();
    return *this;
}

Session& Session::setStrictVacuity(bool enable) {
    bmc_.strictVacuity = enable;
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
    if (state_ < State::Converted)
        convert();
    report_ = ModelChecker::create(bmc_.engine)->check(*ts_, bmc_);
    state_ = State::Proved;
    return *report_;
}

std::optional<uint32_t> Session::checkAssumptions() {
    if (state_ < State::Converted)
        convert();
    return VacuityChecker(*ts_).checkAssumptions(bmc_.depth, bmc_.enableCoi);
}

VacuityReport Session::checkVacuity() {
    if (state_ < State::Converted)
        convert();
    return VacuityChecker(*ts_).check(bmc_);
}

bool Session::writeVcd(const std::string& path,
                       const std::optional<std::string>& propertyName) const {
    if (!ts_ || !report_)
        throw std::logic_error("cannot write VCD before prove() has run");

    VcdWriter writer(*ts_, bmc_.showMonitors);
    for (const auto& res : report_->results) {
        if (propertyName && res.name != *propertyName)
            continue;
        if (res.cex.has_value()) {
            writer.writeFile(path, *res.cex);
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
