// SPDX-License-Identifier: MIT
#include "cli_options.hpp"
#include "cli_parser.hpp"

#include <iomanip>
#include <ostream>

namespace formalrnm {

namespace {

void printOption(std::ostream& os, std::string_view usage, std::string_view help) {
    os << "  " << std::left << std::setw(25) << usage << ' ' << help << '\n';
}

} // namespace

void CliParser::printUsage(std::ostream& os) {
    os << "FormalRNM — Bounded Model Checker for SystemVerilog Real Number Models\n\n"
       << "Usage:\n"
       << "  formalrnm <script.tcl>                  Run a Tcl verification script\n"
       << "  formalrnm -f <script.tcl>               Run a Tcl verification script\n"
       << "  formalrnm tcl <script.tcl>              Run a Tcl verification script\n"
       << "  formalrnm shell | -i                    Start interactive Tcl shell\n"
       << "  formalrnm check <file.sv>... [options]  One-shot BMC check\n"
       << "  formalrnm export <file.sv>... [options] Export SMT-LIB2, VMT, or CHC-SMT2\n"
       << "  formalrnm run <job.toml|script.tcl> [override options]\n"
       << "  formalrnm elaborate <file.sv>... [--top <mod>] [-D <def>] [-I <dir>]\n"
       << "  formalrnm --help | --version\n\n"
       << "Options:\n";
    for (const auto& option : cliOptions())
        printOption(os, option.usage, option.help);
    printOption(os, "-h, --help", "Show this help message");
    printOption(os, "-V, --version", "Show version");
}

} // namespace formalrnm
