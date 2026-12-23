// SPDX-License-Identifier: MIT
#include "multi_clock.hpp"

#include "convert.hpp"

#include <algorithm>
#include <compare>
#include <map>
#include <memory>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace formalrnm::frontend {

namespace {

constexpr int kMaxStages = 64;

class ClockRegionLowering {
public:
    ClockRegionLowering(ir::TransitionSystem& ts, const std::vector<ClockRegion>& regions) :
        ts_(ts), regions_(regions), origSignals_(ts.signals) {}

    void run() {
        for (size_t r = 0; r < regions_.size(); ++r) {
            for (ir::SignalId reg : regions_[r].registers)
                regionOfReg_[reg] = r;
        }
        stageSets_.resize(regions_.size());
        stageState_.assign(regions_.size(), Visit::New);
        for (size_t r = 0; r < regions_.size(); ++r)
            stagesOf(r);

        // Compute all rewritten expressions from the original system before installing them.
        std::vector<std::pair<ir::SignalId, ir::ExprPtr>> regDefs;
        for (size_t r = 0; r < regions_.size(); ++r) {
            for (ir::SignalId reg : regions_[r].registers)
                regDefs.emplace_back(reg, finalValue(reg, r));
            if (regions_[r].isProperty)
                lowerPropertyRegion(r);
            else
                lowerBlockAssertions(r);
        }
        for (auto& [reg, def] : regDefs) {
            auto& sig = ts_.signals[reg];
            sig.kind = ir::SignalKind::Wire;
            sig.def = std::move(def);
            sig.next = nullptr;
            sig.init = nullptr;
        }
    }

private:
    enum class Visit : uint8_t { New, Active, Done };

    /// Which value each signal has when an expression is evaluated.
    struct View {
        int stage = -1;                 ///< -1: end of the previous slot.
        std::optional<size_t> bodyOf{}; ///< Stage 0 body: sample unrelated inputs early.

        auto operator<=>(const View&) const = default;
    };

    using LeafSet = std::set<ir::SignalId>;

    bool isRegister(ir::SignalId id) const { return regionOfReg_.contains(id); }

    const ir::Signal& orig(ir::SignalId id) const { return origSignals_[id]; }

    bool isOriginalWire(ir::SignalId id) const {
        return id < origSignals_.size() && orig(id).kind == ir::SignalKind::Wire &&
               !orig(id).isMonitor;
    }

    /// Monitors already advance on the global tick under their own clock; never re-timed.
    bool isMonitor(ir::SignalId id) const {
        return id >= origSignals_.size() || orig(id).isMonitor;
    }

    static void collectVars(const ir::ExprPtr& e, std::unordered_set<const ir::Expr*>& seen,
                            std::vector<ir::SignalId>& out) {
        if (!e || !seen.insert(e.get()).second)
            return;
        if (e->op == ir::Op::Var)
            out.push_back(e->var());
        for (const auto& a : e->args)
            collectVars(a, seen, out);
    }

    /// Inputs and registers that `id` depends on combinationally (itself, if it is one).
    const LeafSet& leavesOf(ir::SignalId id) {
        if (auto it = leaves_.find(id); it != leaves_.end())
            return it->second;
        LeafSet out;
        std::vector<ir::SignalId> work{id};
        std::unordered_set<ir::SignalId> seenSigs;
        std::unordered_set<const ir::Expr*> seenExprs;
        while (!work.empty()) {
            ir::SignalId cur = work.back();
            work.pop_back();
            if (!seenSigs.insert(cur).second || isMonitor(cur))
                continue;
            if (isOriginalWire(cur))
                collectVars(orig(cur).def, seenExprs, work);
            else
                out.insert(cur);
        }
        return leaves_.emplace(id, std::move(out)).first->second;
    }

    // --- Stage analysis ----------------------------------------------------

    std::set<int> stagesOfEvent(const ClockEvent& ev) {
        std::set<int> out;
        for (ir::SignalId leaf : leavesOf(ev.sigId)) {
            if (!isRegister(leaf)) {
                out.insert(0);
                continue;
            }
            for (int s : stagesOf(regionOfReg_.at(leaf)))
                out.insert(s + 1);
        }
        return out;
    }

    const std::set<int>& stagesOf(size_t r) {
        if (stageState_[r] == Visit::Done)
            return stageSets_[r];
        const auto& region = regions_[r];
        const std::string at = region.location.empty() ? "" : " at " + region.location;
        if (stageState_[r] == Visit::Active) {
            throw ConvertError("event feedback: the event control" + at +
                               " depends without delay on a register that it triggers itself; "
                               "such self-timed loops are not supported");
        }
        stageState_[r] = Visit::Active;
        std::set<int> stages;
        for (const auto& ev : region.events)
            stages.merge(stagesOfEvent(ev));
        if (!stages.empty() && *stages.rbegin() > kMaxStages)
            throw ConvertError("event chain" + at + " is longer than " +
                               std::to_string(kMaxStages) + " delta stages");
        stageSets_[r] = std::move(stages);
        stageState_[r] = Visit::Done;
        return stageSets_[r];
    }

    // --- Values at a stage --------------------------------------------------

    ir::SignalId addMonitor(std::string name, const ir::Sort& sort, ir::SignalKind kind) {
        return ts_.addSignal({
            .name = "__mon_" + std::move(name),
            .sort = sort,
            .kind = kind,
            .isMonitor = true,
        });
    }

    /// Value at the end of the previous slot. At tick 0 this is the initial value, so no
    /// edge is seen there.
    ir::ExprPtr previous(ir::SignalId leaf) {
        if (auto it = previous_.find(leaf); it != previous_.end())
            return ts_.ref(it->second);
        auto id = addMonitor("prev_" + orig(leaf).name, orig(leaf).sort, ir::SignalKind::State);
        ts_.signals[id].next = ts_.ref(leaf);
        ts_.signals[id].init = isRegister(leaf) ? orig(leaf).init : ts_.ref(leaf);
        previous_.emplace(leaf, id);
        return ts_.ref(id);
    }

    /// Value of register `reg` after the updates of `stage`.
    ir::ExprPtr registerAfter(ir::SignalId reg, int stage) {
        const size_t r = regionOfReg_.at(reg);
        const auto& stages = stagesOf(r);
        while (stage >= 0 && !stages.contains(stage))
            --stage;
        if (stage < 0)
            return stages.empty() ? ts_.ref(reg) : previous(reg);
        if (stage == *stages.rbegin())
            return ts_.ref(reg);
        const auto key = std::make_pair(reg, stage);
        if (auto it = staged_.find(key); it != staged_.end())
            return ts_.ref(it->second);
        auto id = addMonitor("stage" + std::to_string(stage) + "_" + orig(reg).name,
                             orig(reg).sort, ir::SignalKind::Wire);
        staged_.emplace(key, id);
        ir::ExprPtr def = updateAt(reg, r, stage);
        ts_.signals[id].def = std::move(def);
        return ts_.ref(id);
    }

    ir::ExprPtr updateAt(ir::SignalId reg, size_t r, int stage) {
        const ir::ExprPtr body = orig(reg).next;
        return ir::mkIte(triggeredAt(r, stage), evaluate(body, bodyView(r, stage)),
                         registerAfter(reg, stage - 1));
    }

    ir::ExprPtr finalValue(ir::SignalId reg, size_t r) {
        const auto& stages = stagesOf(r);
        // Never triggered: the register keeps its initial value forever.
        if (stages.empty())
            return previous(reg);
        ir::ExprPtr val = updateAt(reg, r, *stages.rbegin());
        // The events alone imply this on reachable states; stating it keeps k-induction from
        // starting in states where the reset is active but the register is not reset.
        for (const auto& ar : regions_[r].asyncResets) {
            if (ar.reg == reg && dependsOnInputsOnly(ar.active))
                val = ir::mkIte(ar.active, ar.value, val);
        }
        return val;
    }

    bool dependsOnInputsOnly(const ir::ExprPtr& e) {
        std::unordered_set<const ir::Expr*> seen;
        std::vector<ir::SignalId> vars;
        collectVars(e, seen, vars);
        return std::all_of(vars.begin(), vars.end(), [&](ir::SignalId v) {
            const auto& leaves = leavesOf(v);
            return std::none_of(leaves.begin(), leaves.end(),
                                [&](ir::SignalId leaf) { return isRegister(leaf); });
        });
    }

    static View bodyView(size_t r, int stage) {
        return stage == 0 ? View{0, r} : View{stage, std::nullopt};
    }

    /// Value of an input or register in `view`; null if it equals the settled value.
    ir::ExprPtr leafValue(ir::SignalId leaf, const View& view) {
        ir::ExprPtr val;
        if (view.stage < 0) {
            val = previous(leaf);
        } else if (isRegister(leaf)) {
            val = registerAfter(leaf, view.stage - 1);
        } else if (view.bodyOf && !feedsTrigger(*view.bodyOf, leaf)) {
            val = previous(leaf);
        } else {
            return nullptr;
        }
        return val->op == ir::Op::Var && val->var() == leaf ? nullptr : val;
    }

    bool feedsTrigger(size_t r, ir::SignalId leaf) {
        return std::any_of(regions_[r].events.begin(), regions_[r].events.end(),
                           [&](const ClockEvent& ev) { return leavesOf(ev.sigId).contains(leaf); });
    }

    /// Value of any signal in `view`. Wires that differ from their settled value get a shadow
    /// copy evaluated in that view.
    ir::ExprPtr signalValue(ir::SignalId id, const View& view) {
        if (isMonitor(id))
            return nullptr;
        if (!isOriginalWire(id))
            return leafValue(id, view);
        const auto key = std::make_pair(id, view);
        if (auto it = shadows_.find(key); it != shadows_.end())
            return it->second ? ts_.ref(*it->second) : nullptr;
        const LeafSet leaves = leavesOf(id);
        const bool differs = std::any_of(leaves.begin(), leaves.end(), [&](ir::SignalId leaf) {
            return leafValue(leaf, view) != nullptr;
        });
        if (!differs) {
            shadows_.emplace(key, std::nullopt);
            return nullptr;
        }
        const std::string tag =
            view.stage < 0 ? "prev" : "at" + std::to_string(view.stage) +
                                          (view.bodyOf ? "r" + std::to_string(*view.bodyOf) : "");
        auto shadow = addMonitor(tag + "_" + orig(id).name, orig(id).sort, ir::SignalKind::Wire);
        shadows_.emplace(key, shadow); // before recursing: bit-sliced wires may read themselves
        ir::ExprPtr def = evaluate(orig(id).def, view);
        ts_.signals[shadow].def = std::move(def);
        return ts_.ref(shadow);
    }

    ir::ExprPtr evaluate(const ir::ExprPtr& e, const View& view) {
        if (!e)
            return e;
        const auto key = std::make_pair(e.get(), view);
        if (auto it = exprs_.find(key); it != exprs_.end())
            return it->second;
        ir::ExprPtr out = e;
        if (e->op == ir::Op::Var) {
            if (auto v = signalValue(e->var(), view))
                out = v;
        } else if (!e->args.empty()) {
            bool changed = false;
            std::vector<ir::ExprPtr> args;
            args.reserve(e->args.size());
            for (const auto& a : e->args) {
                args.push_back(evaluate(a, view));
                changed = changed || args.back() != a;
            }
            if (changed) {
                auto node = std::make_shared<ir::Expr>(*e);
                node->args = std::move(args);
                out = std::move(node);
            }
        }
        exprs_.emplace(key, out);
        keepAlive_.push_back(e);
        return out;
    }

    // --- Triggers -------------------------------------------------------------

    ir::ExprPtr firstTick() {
        if (!firstTick_) {
            firstTick_ = addMonitor("first_tick", ir::Sort::boolean(), ir::SignalKind::State);
            ts_.signals[*firstTick_].init = ir::mkTrue();
            ts_.signals[*firstTick_].next = ir::mkFalse();
        }
        return ts_.ref(*firstTick_);
    }

    ir::ExprPtr triggeredAt(size_t r, int stage) {
        const auto key = std::make_pair(r, stage);
        if (auto it = triggers_.find(key); it != triggers_.end())
            return ts_.ref(it->second);
        ir::ExprPtr any = ir::mkFalse();
        for (const auto& ev : regions_[r].events) {
            if (!stagesOfEvent(ev).contains(stage))
                continue;
            const ir::ExprPtr sig = ts_.ref(ev.sigId);
            const ir::ExprPtr before = evaluate(sig, View{stage - 1, std::nullopt});
            const ir::ExprPtr after = evaluate(sig, View{stage, std::nullopt});
            switch (ev.edge) {
                case ClockEvent::Edge::Pos:
                    any = ir::mkOr(any, ir::mkAnd(ir::mkNot(before), after));
                    break;
                case ClockEvent::Edge::Neg:
                    any = ir::mkOr(any, ir::mkAnd(before, ir::mkNot(after)));
                    break;
                case ClockEvent::Edge::Change:
                    // Simulation start assigns the first values, which is itself a change.
                    any = ir::mkOr(any, ir::mkOr(firstTick(), ir::mkExpr(ir::Op::Ne,
                                                                         ir::Sort::boolean(),
                                                                         {before, after})));
                    break;
            }
        }
        auto id = addMonitor("trig" + std::to_string(r) + "_" + std::to_string(stage),
                             ir::Sort::boolean(), ir::SignalKind::Wire);
        ts_.signals[id].def = any;
        triggers_.emplace(key, id);
        return ts_.ref(id);
    }

    ir::ExprPtr triggered(size_t r) {
        ir::ExprPtr any = ir::mkFalse();
        for (int s : stagesOf(r))
            any = ir::mkOr(any, triggeredAt(r, s));
        return any;
    }

    // --- Assertions -------------------------------------------------------------

    void lowerPropertyRegion(size_t r) {
        const auto& region = regions_[r];
        const ir::ExprPtr trig = triggered(r);
        const View sampled{};
        for (ir::SignalId mon : region.monitors) {
            ir::ExprPtr next =
                ir::mkIte(trig, evaluate(orig(mon).next, sampled), ts_.ref(mon));
            const bool cancellable = std::find(region.obligations.begin(), region.obligations.end(),
                                               mon) != region.obligations.end();
            if (cancellable && region.disable)
                next = ir::mkAnd(ir::mkNot(region.disable), next);
            ts_.signals[mon].next = std::move(next);
        }
        for (size_t idx : region.properties) {
            const ir::Property p = ts_.properties[idx];
            const ir::ExprPtr enable = p.enable ? evaluate(p.enable, sampled) : ir::mkTrue();
            const ir::ExprPtr cond = evaluate(p.cond, sampled);
            const ir::ExprPtr antecedent = evaluate(p.antecedent, sampled);
            ts_.properties[idx].enable = ir::mkAnd(trig, enable);
            ts_.properties[idx].cond = cond;
            ts_.properties[idx].antecedent = antecedent;
        }
    }

    /// Immediate assertions and `$past` inside a clocked block run whenever the body runs.
    void lowerBlockAssertions(size_t r) {
        const auto& region = regions_[r];
        const std::set<int> stages = stagesOf(r);
        if (!region.monitors.empty() && stages.size() > 1) {
            throw ConvertError("sampled value functions in a block that can trigger more than once "
                               "per time slot are not supported" +
                               (region.location.empty() ? "" : " at " + region.location));
        }
        for (ir::SignalId mon : region.monitors) {
            ir::ExprPtr next = ts_.ref(mon);
            for (int s : stages)
                next = ir::mkIte(triggeredAt(r, s), evaluate(orig(mon).next, bodyView(r, s)), next);
            ts_.signals[mon].next = std::move(next);
        }
        for (size_t idx : region.properties) {
            const ir::Property p = ts_.properties[idx];
            const bool isCover = p.kind == ir::Property::Kind::Cover;
            ir::ExprPtr enable = ir::mkFalse();
            ir::ExprPtr cond = isCover ? ir::mkFalse() : ir::mkTrue();
            for (int s : stages) {
                const View view = bodyView(r, s);
                ir::ExprPtr active = triggeredAt(r, s);
                if (p.enable)
                    active = ir::mkAnd(active, evaluate(p.enable, view));
                const ir::ExprPtr holds = evaluate(p.cond, view);
                enable = ir::mkOr(enable, active);
                cond = isCover ? ir::mkOr(cond, ir::mkAnd(active, holds))
                               : ir::mkAnd(cond, ir::mkImplies(active, holds));
            }
            ts_.properties[idx].enable = enable;
            ts_.properties[idx].cond = cond;
        }
    }

    ir::TransitionSystem& ts_;
    const std::vector<ClockRegion>& regions_;
    const std::vector<ir::Signal> origSignals_; ///< Snapshot: rewriting always reads originals.
    std::unordered_map<ir::SignalId, size_t> regionOfReg_;
    std::unordered_map<ir::SignalId, LeafSet> leaves_;
    std::vector<std::set<int>> stageSets_;
    std::vector<Visit> stageState_;
    std::unordered_map<ir::SignalId, ir::SignalId> previous_;
    std::map<std::pair<ir::SignalId, int>, ir::SignalId> staged_;
    std::map<std::pair<ir::SignalId, View>, std::optional<ir::SignalId>> shadows_;
    std::map<std::pair<const ir::Expr*, View>, ir::ExprPtr> exprs_;
    std::vector<ir::ExprPtr> keepAlive_; ///< `exprs_` is keyed by node address.
    std::map<std::pair<size_t, int>, ir::SignalId> triggers_;
    std::optional<ir::SignalId> firstTick_;
};

} // namespace

void lowerClockRegions(ir::TransitionSystem& ts, const std::vector<ClockRegion>& regions) {
    ClockRegionLowering(ts, regions).run();
    ts.eventDriven = true;
}

} // namespace formalrnm::frontend
