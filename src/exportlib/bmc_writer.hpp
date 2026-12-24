// SPDX-License-Identifier: MIT
//
// SMT-LIB2 export of bounded model checking.
#pragma once

#include "smt_writer.hpp"

#include <string>
#include <vector>

namespace formalrnm::smt {

/// The first `depth` steps of the system, unrolled into one satisfiability query.
class BmcWriter final : public SmtWriter {
public:
    BmcWriter(std::ostream& os, const ExportProblem& problem, const SmtExportOptions& options);

    void write() override;

private:
    void writeHeader();
    void declareSignals();
    void writeStep(uint32_t t);
    void writeQuery();

    /// Equations for the wires at step `t`, the initial state, and the transition to `t + 1`.
    std::vector<std::string> emitSystem(ExprEmitter& em, uint32_t t) const;

    std::vector<std::vector<std::string>> stepSyms_; ///< Per step, the symbol of each signal.
    std::vector<std::string> goals_;
    /// Names the conjunction of all assumptions up to the current step. A hit at step `t` depends
    /// only on the assumptions of steps 0..t, as in the BMC engine; asserting the assumptions of
    /// all steps would hide hits on traces that cannot be continued to the full depth.
    std::string assumesHold_;
};

} // namespace formalrnm::smt
