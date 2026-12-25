// SPDX-License-Identifier: MIT
#include "signal_drivers.hpp"

#include "expr_visitor.hpp"
#include "type_converter.hpp"

#include <algorithm>

namespace formalrnm::frontend {

namespace {

bool exprSameConst(const ir::ExprPtr& a, const ir::ExprPtr& b) {
    if (a == b)
        return true;
    if (!a || !b || a->op != b->op || !(a->sort == b->sort))
        return false;
    if (a->op == ir::Op::ConstBV)
        return a->bits() == b->bits();
    if (a->op == ir::Op::ConstReal)
        return a->text() == b->text();
    return false;
}

} // namespace

bool isPureConstExpr(const ir::ExprPtr& e) {
    ir::VisitedSet visited;
    return e && !ir::anyNode(e, visited, [](const ir::Expr& n) { return n.op == ir::Op::Var; });
}

bool SignalDrivers::DriverInfo::hasWireDriver() const {
    return hasWholeWireDriver ||
           std::find(drivenWireBits.begin(), drivenWireBits.end(), true) != drivenWireBits.end();
}

SignalDrivers::DriverInfo& SignalDrivers::info(ir::SignalId id) {
    if (infos_.size() <= id)
        infos_.resize(static_cast<size_t>(id) + 1);
    return infos_[id];
}

void SignalDrivers::bindWire(ir::SignalId id, const ir::ExprPtr& rhs,
                                    const std::string& loc) {
    auto& sig = ts_.signals[id];
    auto& info = this->info(id);
    if (info.hasStateNextDriver) {
        throw ConvertError("signal '" + sig.name +
                           "' is driven by both sequential and combinational logic" +
                           atLocation(loc));
    }
    if (info.hasWireDriver()) {
        throw ConvertError("multiple drivers for signal '" + sig.name + "'" + atLocation(loc));
    }
    info.hasWholeWireDriver = true;
    info.wireDriverLoc = loc;
    sig.kind = ir::SignalKind::Wire;
    sig.def = TypeConverter::coerceSort(rhs, sig.sort);
}

void SignalDrivers::bindWireSlice(ir::SignalId id, uint32_t hi, uint32_t lo,
                                         const ir::ExprPtr& rhs, const std::string& loc) {
    auto& sig = ts_.signals[id];
    auto& info = this->info(id);
    if (info.hasStateNextDriver) {
        throw ConvertError("signal '" + sig.name +
                           "' is driven by both sequential and combinational logic" +
                           atLocation(loc));
    }
    if (info.hasWholeWireDriver) {
        throw ConvertError("multiple drivers for signal '" + sig.name + "'" + atLocation(loc));
    }
    if (info.drivenWireBits.size() < sig.sort.width)
        info.drivenWireBits.resize(sig.sort.width, false);
    for (uint32_t b = lo; b <= hi && b < sig.sort.width; ++b) {
        if (info.drivenWireBits[b]) {
            throw ConvertError("multiple drivers on overlapping bit slice [" + std::to_string(hi) +
                               ":" + std::to_string(lo) + "] of signal '" + sig.name + "'" +
                               atLocation(loc));
        }
        info.drivenWireBits[b] = true;
    }
    if (info.wireDriverLoc.empty())
        info.wireDriverLoc = loc;
    sig.kind = ir::SignalKind::Wire;
    ir::ExprPtr base = sig.def ? sig.def : TypeConverter::defaultZero(sig.sort);
    sig.def = TypeConverter::replaceSlice(base, sig.sort.width, hi, lo, rhs);
}

void SignalDrivers::bindStateNext(ir::SignalId id, const ir::ExprPtr& val,
                                   const std::string& loc) {
    auto& sig = ts_.signals[id];
    auto& info = this->info(id);
    if (info.hasWireDriver()) {
        throw ConvertError("signal '" + sig.name +
                           "' is driven by both sequential and combinational logic" +
                           atLocation(loc));
    }
    if (info.hasStateNextDriver) {
        throw ConvertError("multiple sequential drivers for signal '" + sig.name + "'" +
                           atLocation(loc));
    }
    info.hasStateNextDriver = true;
    sig.kind = ir::SignalKind::State;
    sig.next = TypeConverter::coerceSort(val, sig.sort);
}

void SignalDrivers::bindResetInit(ir::SignalId id, const ir::ExprPtr& val,
                                   const std::string& loc) {
    auto& sig = ts_.signals[id];
    auto& info = this->info(id);
    if (info.hasResetInit) {
        throw ConvertError("multiple reset initializers for signal '" + sig.name + "'" +
                           atLocation(loc));
    }
    info.hasResetInit = true;
    info.resetInit = TypeConverter::coerceSort(val, sig.sort);
}

void SignalDrivers::bindExplicitInit(ir::SignalId id, const ir::ExprPtr& val, bool fromVarDecl,
                                      const std::string& loc) {
    auto& sig = ts_.signals[id];
    auto& info = this->info(id);
    ir::ExprPtr coerced = TypeConverter::coerceSort(val, sig.sort);

    if (fromVarDecl) {
        if (info.hasVarInit) {
            throw ConvertError("multiple variable initializers for signal '" + sig.name + "'" +
                               atLocation(loc));
        }
        info.hasVarInit = true;
        info.declaredInit = coerced;
        if (info.hasInitialBlockInit) {
            if (!exprSameConst(coerced, info.explicitInit)) {
                diag_.warn("initial block overrides variable declaration initializer for signal '" +
                           sig.name + "'" + atLocation(loc));
            }
            return; // IEEE 1800 §6.8: initial block executes after variable declaration init
        }
        info.explicitInit = std::move(coerced);
        info.initLoc = loc;
    } else {
        if (info.hasInitialBlockInit) {
            throw ConvertError("multiple initial blocks driving signal '" + sig.name + "'" +
                               atLocation(loc));
        }
        info.hasInitialBlockInit = true;
        // The initializer of a local variable has no location; its use is not a contradiction.
        if (info.hasVarInit && !info.initLoc.empty() &&
            !exprSameConst(coerced, info.explicitInit)) {
            diag_.warn("initial block overrides variable declaration initializer for signal '" +
                       sig.name + "'" + atLocation(loc));
        }
        info.explicitInit = std::move(coerced);
        info.initLoc = loc;
    }
}

void SignalDrivers::bindValueBeforeStart(ir::SignalId id, const ir::ExprPtr& before) {
    info(id).beforeStart = before;
}

void SignalDrivers::readAtStart(ir::ExprPtr& e) {
    e = startValues_.apply(e);
}

void SignalDrivers::bindGeneratedClock(ir::SignalId id, const std::string& loc) {
    bindStateNext(id, ts_.ref(id), loc); // rejects other drivers
    info(id).isGeneratedClock = true;
    ts_.signals[id].kind = ir::SignalKind::Input;
    ts_.signals[id].next = nullptr;
}

ir::ExprPtr SignalDrivers::declaredInit(ir::SignalId id) {
    return info(id).declaredInit;
}

void SignalDrivers::finalizeUndrivenBits() {
    for (ir::SignalId id = 0; id < infos_.size(); ++id) {
        const std::vector<bool> driven = infos_[id].drivenWireBits;
        if (infos_[id].hasWholeWireDriver || !infos_[id].hasWireDriver())
            continue;
        const uint32_t width = ts_.signals[id].sort.width;
        ir::ExprPtr unknown;
        std::string ranges;
        for (uint32_t lo = 0; lo < width; ++lo) {
            if (driven[lo])
                continue;
            uint32_t hi = lo;
            while (hi + 1 < width && !driven[hi + 1])
                ++hi;
            if (!unknown) {
                unknown = ts_.ref(ts_.addSignal({
                    .name = "__undriven_" + ts_.signals[id].name,
                    .sort = ir::Sort::bv(width),
                    .kind = ir::SignalKind::Input,
                    .location = infos_[id].wireDriverLoc,
                }));
            }
            ts_.signals[id].def = TypeConverter::replaceSlice(ts_.signals[id].def, width, hi, lo,
                                                              ir::mkExtract(unknown, hi, lo));
            ranges += (ranges.empty() ? "" : ", ") +
                      (hi == lo ? "[" + std::to_string(lo) + "]"
                                : "[" + std::to_string(hi) + ":" + std::to_string(lo) + "]");
            lo = hi;
        }
        if (unknown) {
            diag_.warn("bits " + ranges + " of '" + ts_.signals[id].name +
                       "' have no driver and are modelled as arbitrary values each " +
                       ts_.stepName());
        }
    }
}

void SignalDrivers::finalizeInitializers() {
    for (ir::SignalId id = 0; id < infos_.size(); ++id) {
        if (infos_[id].hasInitialBlockInit)
            readAtStart(infos_[id].explicitInit);
    }
    for (ir::SignalId id = 0; id < infos_.size(); ++id) {
        auto& sig = ts_.signals[id];
        const auto& info = infos_[id];
        if (info.isGeneratedClock)
            continue; // cycles count its edges, whatever value it starts with
        if (info.hasWireDriver()) {
            if (info.explicitInit) {
                diag_.warn("initial value on combinational signal '" + sig.name + "'" +
                           atLocation(info.initLoc) +
                           " is superseded by its combinational driver");
            }
            continue;
        }

        if (info.hasStateNextDriver) {
            if (info.explicitInit && info.resetInit) {
                if (!exprSameConst(info.explicitInit, info.resetInit)) {
                    diag_.warn("signal '" + sig.name + "' has both an explicit initializer" +
                               atLocation(info.initLoc) +
                               " and a different async reset value; using explicit initializer for "
                               "initial state");
                }
                sig.init = info.explicitInit;
            } else if (info.resetInit) {
                sig.init = info.resetInit;
            } else if (info.explicitInit) {
                sig.init = info.explicitInit;
            }
            continue;
        }

        // Neither wire driver nor sequential next-state driver: only initializer(s).
        if (info.explicitInit) {
            if (isPureConstExpr(info.explicitInit)) {
                sig.kind = ir::SignalKind::Wire;
                sig.def = info.explicitInit;
            } else {
                sig.kind = ir::SignalKind::State;
                sig.init = info.explicitInit;
                sig.next = nullptr;
            }
        } else if (info.resetInit) {
            sig.kind = ir::SignalKind::State;
            sig.init = info.resetInit;
            sig.next = nullptr;
        }
    }
}

} // namespace formalrnm::frontend
