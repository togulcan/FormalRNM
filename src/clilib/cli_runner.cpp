// SPDX-License-Identifier: MIT
#include "cli_runner.hpp"

#include "tcl_shell.hpp"

#include <slang/ast/symbols/InstanceSymbols.h>

#include <iostream>
#include <stdexcept>

namespace formalrnm {

CliRunner::CliRunner(std::ostream& out, std::ostream& err) : out_(out), err_(err) {}

int CliRunner::runElaborate(const JobConfig& job) {
    Session session;
    session.applyJob(job);
    if (!session.elaborate()) {
        err_ << session.lastDiagnostics();
        return 2;
    }
    if (!session.lastDiagnostics().empty())
        err_ << session.lastDiagnostics();
    out_ << "Elaborated top module: " << session.design()->top().name << '\n';
    return 0;
}

int CliRunner::runCheck(const JobConfig& job) {
    Session session;
    session.applyJob(job);

    if (!session.elaborate()) {
        err_ << session.lastDiagnostics();
        return 2;
    }
    if (!session.lastDiagnostics().empty())
        err_ << session.lastDiagnostics();

    const auto& ts = session.convert();
    if (job.dumpIr)
        out_ << ir::dump(ts) << '\n';

    const auto& report = session.prove();
    out_ << formatReport(ts, report, job.check.showMonitors);

    if (job.vcdPath) {
        if (session.writeVcd(*job.vcdPath))
            out_ << "Wrote counterexample VCD to " << *job.vcdPath << '\n';
    }

    // Scripts and CI jobs look only at the exit code, so a run that established nothing must not
    // look like a success: no property to check, or assumptions that exclude every behaviour.
    const bool meaningful = !report.results.empty() && report.assumptionsConsistent;
    return meaningful && report.allPassed() ? 0 : 1;
}

int CliRunner::runExport(const CliCommand& cmd) {
    Session session;
    session.applyJob(cmd.job);

    if (!session.elaborate()) {
        err_ << session.lastDiagnostics();
        return 2;
    }
    if (!session.lastDiagnostics().empty())
        err_ << session.lastDiagnostics();

    SmtExportOptions opts;
    opts.format = cmd.exportFormat;
    opts.depth = cmd.job.check.depth;
    opts.enableCoi = cmd.job.check.enableCoi;
    opts.property = cmd.job.check.property;
    opts.logic = cmd.exportLogic;
    opts.includeGetModel = cmd.exportGetModel;

    if (cmd.exportOutput) {
        session.writeSmt(*cmd.exportOutput, opts.format, opts.property, opts);
        out_ << "Wrote " << toString(opts.format) << " export to " << *cmd.exportOutput << '\n';
    } else {
        out_ << session.exportSmt(opts.format, opts.property, opts);
    }
    return 0;
}

int CliRunner::runJob(const CliCommand& cmd) {
    auto job = JobConfigLoader::loadFile(cmd.jobFile);
    if (cmd.overrideDepth)
        job.check.depth = *cmd.overrideDepth;
    if (cmd.overrideEngine)
        job.check.engine = *cmd.overrideEngine;
    if (cmd.overrideEnableCoi)
        job.check.enableCoi = *cmd.overrideEnableCoi;
    if (cmd.overrideCheckVacuity)
        job.check.checkVacuity = *cmd.overrideCheckVacuity;
    if (cmd.overrideStrictVacuity)
        job.check.strictVacuity = *cmd.overrideStrictVacuity;
    if (cmd.overrideSimplePath)
        job.check.simplePath = *cmd.overrideSimplePath;
    if (cmd.overrideTimeoutMs)
        job.check.timeoutMs = *cmd.overrideTimeoutMs;
    if (cmd.overrideRlimit)
        job.check.rlimit = *cmd.overrideRlimit;
    if (cmd.overrideJobs)
        job.check.jobs = *cmd.overrideJobs;
    if (cmd.overrideMaxLoopIterations)
        job.convert.maxLoopIterations = *cmd.overrideMaxLoopIterations;
    if (cmd.overrideMultiClock)
        job.convert.multiClock = true;
    if (cmd.overrideMaxInlineDepth)
        job.convert.maxInlineDepth = *cmd.overrideMaxInlineDepth;
    if (cmd.overrideProperty)
        job.check.property = *cmd.overrideProperty;
    if (cmd.overrideVcd)
        job.vcdPath = *cmd.overrideVcd;
    if (cmd.overrideDumpIr)
        job.dumpIr = *cmd.overrideDumpIr;
    if (cmd.overrideShowMonitors)
        job.check.showMonitors = *cmd.overrideShowMonitors;
    if (cmd.overrideNoReset) {
        job.convert.reset.reset();
        job.convert.autoAsyncReset = false;
    } else if (cmd.overrideReset) {
        bool activeLow = cmd.overrideResetActiveLow.value_or(
            job.convert.reset ? job.convert.reset->activeLow : true);
        job.convert.reset = ResetConfig{.signal = *cmd.overrideReset, .activeLow = activeLow};
    } else if (cmd.overrideResetActiveLow) {
        if (!job.convert.reset) {
            throw std::runtime_error(
                "'--reset-active-low'/'--reset-active-high' requires a configured reset signal");
        }
        job.convert.reset->activeLow = *cmd.overrideResetActiveLow;
    }
    return runCheck(job);
}

int CliRunner::runTcl(const std::string& path) {
    TclShell shell(out_, err_);
    if (!shell.evalFile(path)) {
        err_ << "error: " << shell.lastResult() << '\n';
        return 2;
    }
    if (const auto* rep = shell.session().lastReport())
        return rep->allPassed() ? 0 : 1;
    return 0;
}

int CliRunner::runShell() {
    TclShell shell(out_, err_);
    return shell.runRepl(std::cin);
}

int CliRunner::execute(const CliCommand& cmd) {
    switch (cmd.kind) {
        case CliCommand::Kind::Help:
            CliParser::printUsage(out_);
            return 0;
        case CliCommand::Kind::Version:
            out_ << "formalrnm " << FORMALRNM_VERSION << '\n';
            return 0;
        case CliCommand::Kind::Elaborate:
            return runElaborate(cmd.job);
        case CliCommand::Kind::Check:
            return runCheck(cmd.job);
        case CliCommand::Kind::Export:
            return runExport(cmd);
        case CliCommand::Kind::RunJob:
            return runJob(cmd);
        case CliCommand::Kind::RunTcl:
            return runTcl(cmd.tclFile);
        case CliCommand::Kind::TclShell:
            return runShell();
    }
    return 2;
}

int CliRunner::run(int argc, const char* const* argv) {
    try {
        return execute(CliParser().parse(argc, argv));
    } catch (const std::exception& ex) {
        err_ << "error: " << ex.what() << '\n';
        return 2;
    }
}

int runCli(int argc, const char* const* argv, std::ostream& out, std::ostream& err) {
    return CliRunner(out, err).run(argc, argv);
}

} // namespace formalrnm
