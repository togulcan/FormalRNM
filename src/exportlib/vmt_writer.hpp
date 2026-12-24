// SPDX-License-Identifier: MIT
//
// VMT export for nuXmv, ic3ia, and other symbolic model checkers.
#pragma once

#include "smt_writer.hpp"
#include "wire_order.hpp"

#include <string>
#include <vector>

namespace formalrnm::smt {

/// The system as initial-state predicate, transition relation, and invariant properties.
class VmtWriter final : public SmtWriter {
public:
    VmtWriter(std::ostream& os, const ExportProblem& problem, const SmtExportOptions& options);

    void write() override;

private:
    struct Invariant {
        std::string name;
        std::string body;
    };

    void allocateSymbols();
    void emitTerms();
    bool initReadsMoreThanState() const;

    void writeHeader();
    void writeVariables();
    void writeInvariants();

    ExprEmitter emitter_;
    WireOrder wireOrder_;
    std::vector<ir::SignalId> stateIds_;
    std::vector<std::string> curSyms_;
    std::vector<std::string> nextSyms_;

    std::vector<std::string> initTerms_;
    std::vector<std::string> transTerms_;
    /// Constraints that hold in every step: cyclic wires, auxiliary variables, and assumptions.
    std::vector<std::string> sideTerms_;
    std::vector<Invariant> invariants_;
};

} // namespace formalrnm::smt
