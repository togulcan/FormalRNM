// SPDX-License-Identifier: MIT
//
// Common base of the exporters for the individual file formats.
#pragma once

#include "export_problem.hpp"
#include "expr_emitter.hpp"
#include "smt_exporter.hpp"

#include <memory>
#include <ostream>
#include <string>
#include <vector>

namespace formalrnm::smt {

/// Writes one export problem in one format. To add a format, derive a class, extend `SmtFormat`,
/// and register the class in `create`.
class SmtWriter {
public:
    virtual ~SmtWriter() = default;
    SmtWriter(const SmtWriter&) = delete;
    SmtWriter& operator=(const SmtWriter&) = delete;

    /// Writes the whole file. A writer is used once.
    virtual void write() = 0;

    static std::unique_ptr<SmtWriter> create(std::ostream& os, const ExportProblem& problem,
                                             const SmtExportOptions& options);

protected:
    SmtWriter(std::ostream& os, const ExportProblem& problem, const SmtExportOptions& options);

    void writeTitle(const char* description);
    void writeLogic(const std::string& logic);
    void writeDeclaration(const std::string& symbol, const std::string& sort);
    void writeDefinitions(const ExprEmitter& em);

    /// The logic requested by the user, or the narrowest one that fits.
    std::string logic() const;
    /// The assumptions to include; empty if they are disabled.
    std::vector<const ir::Property*> assumes() const;

    void registerAssumes(ExprEmitter& em) const;
    void registerTargets(ExprEmitter& em) const;
    /// One term per assumption, without trivial ones.
    std::vector<std::string> emitAssumes(ExprEmitter& em) const;
    /// The term that is true where a target is violated or, for covers, hit.
    std::string emitGoal(ExprEmitter& em, const ir::Property& target) const;
    const char* goalName() const { return checkingCovers() ? "cover hit" : "assertion violation"; }

    std::ostream& os() { return os_; }
    const SmtExportOptions& options() const { return options_; }
    const ir::TransitionSystem& ts() const { return problem_.ts(); }
    const std::vector<const ir::Property*>& targets() const { return problem_.targets(); }
    bool checkingCovers() const { return problem_.checkingCovers(); }

    SymbolAllocator syms_;

private:
    std::ostream& os_;
    const ExportProblem& problem_;
    const SmtExportOptions& options_;
};

} // namespace formalrnm::smt
