// SPDX-License-Identifier: MIT
#include "bmc_writer.hpp"

#include <stdexcept>
#include <utility>

namespace formalrnm::smt {

BmcWriter::BmcWriter(std::ostream& os, const ExportProblem& problem,
                     const SmtExportOptions& options) :
    SmtWriter(os, problem, options) {
    if (options.depth == 0)
        throw std::invalid_argument("SMT-LIB2 BMC export requires depth >= 1");
}

void BmcWriter::write() {
    writeHeader();
    declareSignals();
    for (uint32_t t = 0; t < options().depth; ++t)
        writeStep(t);
    writeQuery();
}

void BmcWriter::writeHeader() {
    writeTitle("SMT-LIB2 unrolled BMC export");
    os() << "; Depth: " << options().depth << ' ' << ts().stepName()
         << "(s), Signals: " << ts().signals.size() << ", Properties: " << targets().size() << '\n';
    if (!targets().empty()) {
        os() << "; Query semantics: "
             << (checkingCovers()
                     ? "SAT = cover witness found within depth; UNSAT = unreachable within depth\n"
                     : "SAT = assertion counterexample found within depth; UNSAT = holds up to "
                       "depth\n");
    }
    writeLogic(logic());
}

/// Declares the signals of all steps up front, since transitions refer to the next step.
void BmcWriter::declareSignals() {
    os() << "; --- Signal declarations (" << ts().stepName() << "s 0.." << (options().depth - 1)
         << ") ---\n";
    stepSyms_.resize(options().depth);
    for (uint32_t t = 0; t < options().depth; ++t) {
        for (const auto& sig : ts().signals) {
            stepSyms_[t].push_back(syms_.alloc(sig.name + "@" + std::to_string(t)));
            writeDeclaration(stepSyms_[t].back(), formatSort(sig.sort));
        }
    }
    os() << '\n';
}

std::vector<std::string> BmcWriter::emitSystem(ExprEmitter& em, uint32_t t) const {
    const auto& signals = ts().signals;
    std::vector<std::string> terms;
    for (ir::SignalId id = 0; id < signals.size(); ++id) {
        const auto& sig = signals[id];
        if (sig.kind == ir::SignalKind::Wire && sig.def)
            terms.push_back(equality(stepSyms_[t][id], em.emit(sig.def)));
        else if (sig.kind == ir::SignalKind::State && t == 0 && sig.init)
            terms.push_back(equality(stepSyms_[0][id], em.emit(sig.init)));
    }
    if (t + 1 >= options().depth)
        return terms;
    for (ir::SignalId id = 0; id < signals.size(); ++id) {
        const auto& sig = signals[id];
        if (sig.kind == ir::SignalKind::State)
            terms.push_back(equality(stepSyms_[t + 1][id],
                                     sig.next ? em.emit(sig.next) : stepSyms_[t][id]));
    }
    return terms;
}

void BmcWriter::writeStep(uint32_t t) {
    ExprEmitter em(
        ts(), syms_, [&](ir::SignalId id) { return stepSyms_[t][id]; },
        ExprEmitter::Sharing::DefineFun, "@" + std::to_string(t));
    for (const auto& sig : ts().signals) {
        if (sig.kind == ir::SignalKind::Wire) {
            em.registerRoot(sig.def);
        } else if (sig.kind == ir::SignalKind::State) {
            if (t == 0)
                em.registerRoot(sig.init);
            if (t + 1 < options().depth)
                em.registerRoot(sig.next);
        }
    }
    registerAssumes(em);
    registerTargets(em);

    std::vector<std::string> asserts = emitSystem(em, t);
    std::vector<std::string> assumeTerms = emitAssumes(em);
    std::string assumesDef;
    if (targets().empty()) {
        // No query: the script describes the traces that satisfy every assumption.
        for (auto& term : assumeTerms)
            asserts.push_back(std::move(term));
    } else if (!assumeTerms.empty()) {
        if (!assumesHold_.empty())
            assumeTerms.push_back(assumesHold_);
        assumesHold_ = syms_.alloc("assumes_hold@" + std::to_string(t));
        assumesDef = "(define-fun " + assumesHold_ + " () Bool " + joinAnd(assumeTerms) + ")\n";
    }
    for (const auto* p : targets()) {
        std::string goal = emitGoal(em, *p);
        if (goal != "false")
            goals_.push_back(assumesHold_.empty() ? goal : joinAnd({assumesHold_, goal}));
    }

    os() << "; --- " << (ts().eventDriven ? "Tick " : "Cycle ") << t << " ---\n";
    for (const auto& d : em.auxDecls())
        writeDeclaration(d.name, d.sort);
    writeDefinitions(em);
    for (const auto& term : em.auxConstraints())
        os() << "(assert " << term << ")\n";
    os() << assumesDef;
    for (const auto& term : asserts)
        os() << "(assert " << term << ")\n";
    os() << '\n';
}

void BmcWriter::writeQuery() {
    if (!targets().empty()) {
        os() << "; --- Property query (" << goalName() << ") ---\n";
        os() << "(assert " << joinOr(goals_) << ")\n\n";
    }
    if (options().includeCheckSat) {
        os() << "(check-sat)\n";
        if (options().includeGetModel)
            os() << "(get-model)\n";
        os() << "(exit)\n";
    }
}

} // namespace formalrnm::smt
