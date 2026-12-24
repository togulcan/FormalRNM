// SPDX-License-Identifier: MIT
//
// Constrained Horn Clauses for Z3 Spacer, Golem, and Eldarica.
#pragma once

#include "smt_writer.hpp"
#include "wire_order.hpp"

#include <string>
#include <vector>

namespace formalrnm::smt {

/// The question whether an inductive invariant `Inv` over the state excludes all bad states.
class ChcWriter final : public SmtWriter {
public:
    ChcWriter(std::ostream& os, const ExportProblem& problem, const SmtExportOptions& options);

    void write() override;

private:
    class Clause;

    void allocateSymbols();
    void writeHeader();
    void writeInitiation();
    void writeConsecution();
    void writeQuery();

    std::string invariant(const std::vector<std::string>& args) const;

    WireOrder wireOrder_;
    std::vector<bool> isInlined_; ///< Acyclic wires are expanded and need no variable.
    std::vector<ir::SignalId> stateIds_;
    std::string invName_;
    std::vector<std::string> curSyms_;
    std::vector<std::string> nextSyms_;
};

} // namespace formalrnm::smt
