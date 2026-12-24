// SPDX-License-Identifier: MIT
#include "smt_exporter.hpp"

#include "export_problem.hpp"
#include "smt_writer.hpp"

#include <cctype>
#include <fstream>
#include <ostream>
#include <sstream>
#include <stdexcept>

namespace formalrnm {

const char* toString(SmtFormat fmt) {
    switch (fmt) {
        case SmtFormat::Smt2: return "smt2";
        case SmtFormat::Vmt: return "vmt";
        case SmtFormat::Chc: return "chc";
    }
    return "?";
}

SmtFormat parseSmtFormat(std::string_view name) {
    std::string lower;
    lower.reserve(name.size());
    for (unsigned char c : name)
        lower.push_back(static_cast<char>(std::tolower(c)));
    if (lower == "smt2" || lower == "smtlib2" || lower == "smt-lib2")
        return SmtFormat::Smt2;
    if (lower == "vmt")
        return SmtFormat::Vmt;
    if (lower == "chc" || lower == "horn" || lower == "chc-smt2")
        return SmtFormat::Chc;
    throw std::invalid_argument("unknown SMT export format '" + std::string(name) +
                                "' (expected 'smt2', 'vmt', or 'chc')");
}

SmtExporter::SmtExporter(const ir::TransitionSystem& ts) : ts_(ts) {}

std::string SmtExporter::exportString(const SmtExportOptions& options) const {
    std::ostringstream os;
    write(os, options);
    return os.str();
}

void SmtExporter::write(std::ostream& os, const SmtExportOptions& options) const {
    const smt::ExportProblem problem(ts_, options);
    smt::SmtWriter::create(os, problem, options)->write();
}

void SmtExporter::writeFile(const std::string& path, const SmtExportOptions& options) const {
    std::ofstream os(path);
    if (!os)
        throw std::runtime_error("unable to open SMT export file for writing: " + path);
    write(os, options);
    os.flush();
    if (!os)
        throw std::runtime_error("error writing SMT export file: " + path);
}

std::string exportSmt(const ir::TransitionSystem& ts, const SmtExportOptions& options) {
    return SmtExporter(ts).exportString(options);
}

void writeSmtFile(const std::string& path, const ir::TransitionSystem& ts,
                  const SmtExportOptions& options) {
    SmtExporter(ts).writeFile(path, options);
}

} // namespace formalrnm
