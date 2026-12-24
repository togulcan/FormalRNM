// SPDX-License-Identifier: MIT
#include "chc_writer.hpp"

#include <utility>

namespace formalrnm::smt {

/// One Horn clause under construction: premises, conclusion, and the variables they use.
class ChcWriter::Clause {
public:
    /// Every clause has its own scope, so names may repeat between clauses.
    Clause(ChcWriter& w, const char* suffix) :
        w_(w),
        syms_(w.syms_),
        em_(
            w.ts(), syms_, [&w](ir::SignalId id) { return w.curSyms_[id]; },
            ExprEmitter::Sharing::Let, suffix) {
        em_.setInlineWireLookup([&w](ir::SignalId id) {
            return w.isInlined_[id] ? w.ts().signals[id].def : nullptr;
        });
        for (const auto& sig : w.ts().signals) {
            if (sig.kind == ir::SignalKind::Wire)
                em_.registerRoot(sig.def);
        }
        w.registerAssumes(em_);
    }

    ExprEmitter& emitter() { return em_; }

    void addPremise(std::string term) { premises_.push_back(std::move(term)); }

    /// Adds what holds in every step: the equations of cyclic wires and the assumptions.
    void addStepPremises() {
        for (ir::SignalId id : w_.wireOrder_.cyclic)
            addPremise(equality(w_.curSyms_[id], em_.emit(w_.ts().signals[id].def)));
        for (auto& term : w_.emitAssumes(em_))
            addPremise(std::move(term));
    }

    void write(const std::string& title, const std::string& head, bool usesNextState = false) {
        for (const auto& term : em_.auxConstraints())
            addPremise(term);
        const std::string body = em_.wrapWithLets(
            premises_.empty() ? head : "(=> " + joinAnd(premises_) + " " + head + ")");

        w_.os() << "; --- " << title << " ---\n";
        const auto vars = quantifiedVars(usesNextState);
        if (vars.empty()) {
            w_.os() << "(assert " << body << ")\n\n";
            return;
        }
        w_.os() << "(assert (forall (";
        for (size_t i = 0; i < vars.size(); ++i)
            w_.os() << (i > 0 ? " (" : "(") << vars[i].name << ' ' << vars[i].sort << ')';
        w_.os() << ")\n  " << body << "))\n\n";
    }

private:
    std::vector<ExprEmitter::VarDecl> quantifiedVars(bool usesNextState) const {
        const auto& signals = w_.ts().signals;
        std::vector<bool> used(signals.size(), false);
        for (ir::SignalId id : w_.stateIds_)
            used[id] = true;
        for (ir::SignalId id : w_.wireOrder_.cyclic)
            used[id] = true;
        for (ir::SignalId id : em_.usedSignals())
            used[id] = true;

        std::vector<ExprEmitter::VarDecl> vars;
        for (ir::SignalId id = 0; id < signals.size(); ++id) {
            if (used[id])
                vars.push_back({w_.curSyms_[id], formatSort(signals[id].sort)});
        }
        if (usesNextState) {
            for (ir::SignalId id : w_.stateIds_)
                vars.push_back({w_.nextSyms_[id], formatSort(signals[id].sort)});
        }
        vars.insert(vars.end(), em_.auxDecls().begin(), em_.auxDecls().end());
        return vars;
    }

    ChcWriter& w_;
    SymbolAllocator syms_;
    ExprEmitter em_;
    std::vector<std::string> premises_;
};

ChcWriter::ChcWriter(std::ostream& os, const ExportProblem& problem,
                     const SmtExportOptions& options) :
    SmtWriter(os, problem, options), wireOrder_(computeWireOrder(ts())) {}

void ChcWriter::write() {
    allocateSymbols();
    writeHeader();
    writeInitiation();
    if (!stateIds_.empty())
        writeConsecution();
    if (!targets().empty())
        writeQuery();
    if (options().includeCheckSat)
        os() << "(check-sat)\n(exit)\n";
}

void ChcWriter::allocateSymbols() {
    const auto& signals = ts().signals;
    isInlined_.resize(signals.size(), false);
    for (ir::SignalId id : wireOrder_.acyclic)
        isInlined_[id] = true;

    invName_ = syms_.alloc("Inv");
    curSyms_.resize(signals.size());
    nextSyms_.resize(signals.size());
    for (ir::SignalId id = 0; id < signals.size(); ++id) {
        if (isInlined_[id])
            continue;
        curSyms_[id] = syms_.alloc(signals[id].name);
        if (signals[id].kind == ir::SignalKind::State) {
            nextSyms_[id] = syms_.alloc(signals[id].name + ".next");
            stateIds_.push_back(id);
        }
    }
}

/// `Inv` applied to the state variables in `args`, which is indexed by signal.
std::string ChcWriter::invariant(const std::vector<std::string>& args) const {
    if (stateIds_.empty())
        return invName_;
    std::string out = "(" + invName_;
    for (ir::SignalId id : stateIds_)
        out += " " + args[id];
    return out + ")";
}

void ChcWriter::writeHeader() {
    writeTitle("CHC-SMT2 Horn clauses for Z3 Spacer / Golem / Eldarica");
    os() << "; States: " << stateIds_.size() << ", Properties: " << targets().size() << '\n';
    if (!targets().empty()) {
        os() << "; Query semantics: "
             << (checkingCovers()
                     ? "UNSAT = cover reachable (witness exists); SAT = unreachable for all cycles\n"
                     : "SAT = SAFE (inductive invariant exists); UNSAT = UNSAFE (counterexample "
                       "exists)\n");
    }
    writeLogic(options().logic.empty() ? "HORN" : options().logic);

    os() << "(declare-fun " << invName_ << " (";
    for (size_t i = 0; i < stateIds_.size(); ++i)
        os() << (i > 0 ? " " : "") << formatSort(ts().signals[stateIds_[i]].sort);
    os() << ") Bool)\n\n";
}

/// Every initial state satisfies `Inv`.
void ChcWriter::writeInitiation() {
    Clause clause(*this, "_i");
    for (ir::SignalId id : stateIds_)
        clause.emitter().registerRoot(ts().signals[id].init);
    for (ir::SignalId id : stateIds_) {
        if (const auto& init = ts().signals[id].init)
            clause.addPremise(equality(curSyms_[id], clause.emitter().emit(init)));
    }
    clause.addStepPremises();
    clause.write("Initiation", invariant(curSyms_));
}

/// Every transition preserves `Inv`.
void ChcWriter::writeConsecution() {
    Clause clause(*this, "_t");
    for (ir::SignalId id : stateIds_)
        clause.emitter().registerRoot(ts().signals[id].next);
    clause.addPremise(invariant(curSyms_));
    clause.addStepPremises();
    for (ir::SignalId id : stateIds_) {
        const auto& next = ts().signals[id].next;
        clause.addPremise(
            equality(nextSyms_[id], next ? clause.emitter().emit(next) : curSyms_[id]));
    }
    clause.write("Transition (consecution)", invariant(nextSyms_), /*usesNextState=*/true);
}

/// `Inv` contains no bad state.
void ChcWriter::writeQuery() {
    Clause clause(*this, "_q");
    registerTargets(clause.emitter());
    clause.addPremise(invariant(curSyms_));
    clause.addStepPremises();
    std::vector<std::string> bad;
    for (const auto* p : targets())
        bad.push_back(emitGoal(clause.emitter(), *p));
    clause.addPremise(joinOr(bad));
    clause.write("Safety query (" + std::string(goalName()) + ")", "false");
}

} // namespace formalrnm::smt
