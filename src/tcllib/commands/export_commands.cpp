// SPDX-License-Identifier: MIT
// Waveform and SMT export Tcl commands.
#include "tcl_commands.hpp"

#ifdef FORMALRNM_HAS_TCL

#include "option_registry.hpp"

#include <optional>

namespace formalrnm::tcl {

namespace {

const std::string kWriteVcdUsage = "write_vcd <path> [-property P]";
const std::string kExportOptions =
    "[-format smt2|vmt|chc] [-depth N] [-property P] [-no_coi] [-logic L] [-get_model]";
const std::string kWriteSmtUsage = "write_smt2 <path> " + kExportOptions;
const std::string kExportSmtUsage = "export_smt2 " + kExportOptions + " [-print]";

/// Parser for the options that write_smt2 and export_smt2 share. It changes `options` only, and
/// not the session.
TclOptionParser exportParser(const std::string& usage, SmtExportOptions& options) {
    TclOptionParser parser("usage: " + usage);
    parser.value("-format", [&](std::string_view v) { options.format = parseSmtFormat(v); })
        .value("-depth",
               [&](std::string_view v) {
                   JobConfig job;
                   requireOption("depth").set(job, v);
                   options.depth = job.check.depth;
               })
        .value("-property", [&](std::string_view v) { options.property = v; })
        .flag("-no_coi", [&] { options.enableCoi = false; })
        .value("-logic", [&](std::string_view v) { options.logic = v; })
        .flag("-get_model", [&] { options.includeGetModel = true; });
    return parser;
}

std::string writeVcd(TclCommandContext& ctx, const TclArgs& args) {
    std::optional<std::string> property;
    TclOptionParser("usage: " + kWriteVcdUsage)
        .value("-property", [&](std::string_view v) { property = v; })
        .parse(args, 1);
    return ctx.session.writeVcd(std::string(args[0]), property) ? "1" : "0";
}

std::string writeSmt(TclCommandContext& ctx, const TclArgs& args) {
    SmtExportOptions options = ctx.session.exportOptions();
    exportParser(kWriteSmtUsage, options).parse(args, 1);
    const std::string path(args[0]);
    ctx.session.writeSmt(path, options);
    return path;
}

std::string exportSmt(TclCommandContext& ctx, const TclArgs& args) {
    SmtExportOptions options = ctx.session.exportOptions();
    bool print = false;
    exportParser(kExportSmtUsage, options).flag("-print", [&] { print = true; }).parse(args);
    std::string text = ctx.session.exportSmt(options);
    if (print)
        ctx.out << text;
    return text;
}

} // namespace

void registerExportCommands(TclCommandList& cmds) {
    constexpr size_t any = SimpleCommand::kAnyNumber;
    cmds.push_back(std::make_unique<SimpleCommand>("write_vcd", kWriteVcdUsage, 1, any, writeVcd));
    cmds.push_back(
        std::make_unique<SimpleCommand>("write_smt2", kWriteSmtUsage, 1, any, writeSmt));
    cmds.push_back(
        std::make_unique<SimpleCommand>("export_smt2", kExportSmtUsage, 0, any, exportSmt));
}

} // namespace formalrnm::tcl

#endif // FORMALRNM_HAS_TCL
