// SPDX-License-Identifier: MIT
#include "vmt_writer.hpp"

#include "expr_visitor.hpp"

#include <algorithm>
#include <utility>

namespace formalrnm::smt {

namespace {

/// True if an expression over the state also depends on inputs or on auxiliary variables.
bool readsMoreThanState(const ir::TransitionSystem& ts, const ir::ExprPtr& e,
                        ir::VisitedSet& visited) {
    return ir::anyNode(e, visited, [&](const ir::Expr& node) {
        switch (node.op) {
            case ir::Op::RealToIntRound:
            case ir::Op::RealToIntTrunc:
            case ir::Op::Div:
            case ir::Op::Mod: return true; // may introduce auxiliary variables
            case ir::Op::Var: {
                const auto& sig = ts.signals.at(node.var());
                return sig.kind == ir::SignalKind::Input ||
                       (sig.kind == ir::SignalKind::Wire &&
                        readsMoreThanState(ts, sig.def, visited));
            }
            default: return false;
        }
    });
}

} // namespace

VmtWriter::VmtWriter(std::ostream& os, const ExportProblem& problem,
                     const SmtExportOptions& options) :
    SmtWriter(os, problem, options),
    emitter_(
        ts(), syms_, [this](ir::SignalId id) { return curSyms_[id]; },
        ExprEmitter::Sharing::DefineFun, ""),
    wireOrder_(computeWireOrder(ts())) {}

void VmtWriter::write() {
    allocateSymbols();
    emitTerms();

    writeHeader();
    writeVariables();
    if (!emitter_.helperDefs().empty()) {
        os() << "\n; --- Shared subexpressions & combinational wires ---\n";
        writeDefinitions(emitter_);
    }
    os() << "\n; --- Initial state & transition relation ---\n";
    os() << "(define-fun .init () Bool (! " << joinAnd(initTerms_) << " :init true))\n";
    os() << "(define-fun .trans () Bool (! " << joinAnd(transTerms_) << " :trans true))\n";
    writeInvariants();
}

void VmtWriter::allocateSymbols() {
    syms_.reserve(".init");
    syms_.reserve(".trans");
    curSyms_.resize(ts().signals.size());
    nextSyms_.resize(ts().signals.size());
    for (ir::SignalId id = 0; id < ts().signals.size(); ++id) {
        const auto& sig = ts().signals[id];
        curSyms_[id] = syms_.alloc(sig.name);
        if (sig.kind == ir::SignalKind::State) {
            nextSyms_[id] = syms_.alloc(sig.name + ".next");
            stateIds_.push_back(id);
        }
    }
}

/// Translates everything before the first line is written, because auxiliary variables must be
/// declared before the definitions that use them.
void VmtWriter::emitTerms() {
    const auto& signals = ts().signals;
    for (const auto& sig : signals)
        sig.forEachExpr([&](const ir::ExprPtr& e) { emitter_.registerRoot(e); });
    registerAssumes(emitter_);
    registerTargets(emitter_);

    for (ir::SignalId id : wireOrder_.acyclic) {
        std::string body = emitter_.emit(signals[id].def);
        emitter_.addNamedDef(curSyms_[id], formatSort(signals[id].sort), std::move(body));
    }
    for (ir::SignalId id : wireOrder_.cyclic)
        sideTerms_.push_back(equality(curSyms_[id], emitter_.emit(signals[id].def)));
    for (ir::SignalId id : stateIds_) {
        if (signals[id].init)
            initTerms_.push_back(equality(curSyms_[id], emitter_.emit(signals[id].init)));
    }
    std::vector<std::string> assumeTerms = emitAssumes(emitter_);
    std::vector<std::string> nextTerms;
    for (ir::SignalId id : stateIds_) {
        const auto& next = signals[id].next;
        nextTerms.push_back(equality(nextSyms_[id], next ? emitter_.emit(next) : curSyms_[id]));
    }
    for (const auto* p : targets()) {
        invariants_.push_back({p->name, checkingCovers()
                                            ? "(not " + emitter_.emitCoverHit(*p) + ")"
                                            : emitter_.emitPropertyHolds(*p)});
    }

    // Only now are all auxiliary constraints known.
    const auto& aux = emitter_.auxConstraints();
    sideTerms_.insert(sideTerms_.end(), aux.begin(), aux.end());
    sideTerms_.insert(sideTerms_.end(), assumeTerms.begin(), assumeTerms.end());

    if (initReadsMoreThanState() || !wireOrder_.cyclic.empty())
        initTerms_.insert(initTerms_.end(), sideTerms_.begin(), sideTerms_.end());
    transTerms_ = sideTerms_;
    transTerms_.insert(transTerms_.end(), nextTerms.begin(), nextTerms.end());
}

bool VmtWriter::initReadsMoreThanState() const {
    ir::VisitedSet visited;
    return std::any_of(stateIds_.begin(), stateIds_.end(), [&](ir::SignalId id) {
        return readsMoreThanState(ts(), ts().signals[id].init, visited);
    });
}

void VmtWriter::writeHeader() {
    writeTitle("VMT symbolic transition system for nuXmv / ic3ia");
    os() << "; States: " << stateIds_.size() << ", Signals: " << ts().signals.size()
         << ", Properties: " << invariants_.size() << '\n';
    writeLogic(logic());
}

void VmtWriter::writeVariables() {
    const auto& signals = ts().signals;
    os() << "; --- State variables ---\n";
    for (ir::SignalId id : stateIds_) {
        writeDeclaration(curSyms_[id], formatSort(signals[id].sort));
        writeDeclaration(nextSyms_[id], formatSort(signals[id].sort));
    }
    for (size_t i = 0; i < stateIds_.size(); ++i) {
        const ir::SignalId id = stateIds_[i];
        os() << "(define-fun " << syms_.alloc(".sv_" + std::to_string(i)) << " () "
             << formatSort(signals[id].sort) << " (! " << curSyms_[id] << " :next "
             << nextSyms_[id] << "))\n";
    }

    os() << "\n; --- Inputs & auxiliary variables ---\n";
    std::vector<bool> isDefined(signals.size(), false);
    for (ir::SignalId id : wireOrder_.acyclic)
        isDefined[id] = true;
    for (ir::SignalId id = 0; id < signals.size(); ++id) {
        if (signals[id].kind != ir::SignalKind::State && !isDefined[id])
            writeDeclaration(curSyms_[id], formatSort(signals[id].sort));
    }
    for (const auto& d : emitter_.auxDecls())
        writeDeclaration(d.name, d.sort);
}

void VmtWriter::writeInvariants() {
    if (invariants_.empty())
        return;
    const std::string sideCond = joinAnd(sideTerms_);
    os() << "\n; --- Invariant properties ---\n";
    for (size_t i = 0; i < invariants_.size(); ++i) {
        const auto& inv = invariants_[i];
        if (checkingCovers())
            os() << "; Cover property '" << inv.name << "' (reachable iff invariant fails)\n";
        else
            os() << "; Assert property '" << inv.name << "'\n";
        const std::string guarded =
            sideCond == "true" ? inv.body : "(=> " + sideCond + " " + inv.body + ")";
        os() << "(define-fun " << syms_.alloc(".prop_" + std::to_string(i)) << " () Bool (! "
             << guarded << " :invar-property " << i << "))\n";
    }
}

} // namespace formalrnm::smt
