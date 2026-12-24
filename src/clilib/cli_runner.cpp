// SPDX-License-Identifier: MIT
#include "cli_runner.hpp"

#include "cli_parser.hpp"
#include "tcl_shell.hpp"

#include <slang/ast/symbols/InstanceSymbols.h>

#include <iostream>
#include <exception>

namespace formalrnm {

CliRunner::CliRunner(std::ostream& out, std::ostream& err) : out_(out), err_(err) {}

bool CliRunner::load(Session& session, const JobConfig& job) {
    session.applyJob(job);
    const bool ok = session.elaborate();
    err_ << session.lastDiagnostics();
    return ok;
}

int CliRunner::runElaborate(const JobConfig& job) {
    Session session;
    if (!load(session, job))
        return 2;
    out_ << "Elaborated top module: " << session.design()->top().name << '\n';
    return 0;
}

int CliRunner::runCheck(const JobConfig& job) {
    Session session;
    if (!load(session, job))
        return 2;

    const auto& ts = session.convert();
    if (job.dumpIr)
        out_ << ir::dump(ts) << '\n';

    const auto& report = session.prove();
    out_ << formatReport(ts, report,
                         {.showTrace = job.check.showTrace,
                          .includeMonitors = job.check.showMonitors});
    if (job.vcdPath && session.writeVcd(*job.vcdPath))
        out_ << "Wrote counterexample VCD to " << *job.vcdPath << '\n';

    // Scripts and CI jobs look only at the exit code, so a run that established nothing must not
    // look like a success: no property to check, or assumptions that exclude every behaviour.
    const bool meaningful = !report.results.empty() && report.assumptionsConsistent;
    return meaningful && report.allPassed() ? 0 : 1;
}

int CliRunner::runExport(const CliCommand& cmd) {
    Session session;
    if (!load(session, cmd.job))
        return 2;

    SmtExportOptions options = session.exportOptions();
    options.format = cmd.exportFormat;
    options.logic = cmd.exportLogic;
    options.includeGetModel = cmd.exportGetModel;
    if (cmd.exportOutput) {
        session.writeSmt(*cmd.exportOutput, options);
        out_ << "Wrote " << toString(options.format) << " export to " << *cmd.exportOutput << '\n';
    } else {
        out_ << session.exportSmt(options);
    }
    return 0;
}

int CliRunner::runJob(const CliCommand& cmd) {
    JobConfig job = JobConfigLoader::loadFile(cmd.jobFile);
    cmd.applyOverrides(job);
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
