// SPDX-License-Identifier: MIT
#include "system_functions.hpp"

#include "const_eval.hpp"
#include "convert.hpp"
#include "expr_converter.hpp"
#include "type_converter.hpp"

#include <slang/ast/EvalContext.h>
#include <slang/ast/expressions/CallExpression.h>
#include <slang/ast/expressions/MiscExpressions.h>
#include <slang/ast/symbols/VariableSymbols.h>
#include <slang/ast/symbols/InstanceSymbols.h>
#include <slang/ast/types/AllTypes.h>
#include <slang/ast/types/Type.h>
#include <slang/numeric/ConstantValue.h>

#include <unordered_set>
#include <utility>
#include <vector>

namespace formalrnm::frontend {

namespace ast = slang::ast;

namespace {

/// Optional arguments may be left out in the middle of the list: `$past(x, , gate)`.
template <typename Args>
bool hasArg(const Args& args, size_t i) {
    return i < args.size() && args[i]->kind != ast::ExpressionKind::EmptyArgument;
}

} // namespace

const std::unordered_map<std::string_view, SystemFunctions::Handler>& SystemFunctions::handlers() {
    static const std::unordered_map<std::string_view, Handler> table{
        {"$countones", &SystemFunctions::countOnes},
        {"$onehot", &SystemFunctions::countOnes},
        {"$onehot0", &SystemFunctions::countOnes},
        {"$isunknown", &SystemFunctions::isUnknown},
        {"$itor", &SystemFunctions::intToReal},
        {"$rtoi", &SystemFunctions::realToInt},
        {"size", &SystemFunctions::arraySize},
        {"$size", &SystemFunctions::arraySize},
        {"$signed", &SystemFunctions::changeSign},
        {"$unsigned", &SystemFunctions::changeSign},
        {"$random", &SystemFunctions::randomValue},
        {"$urandom", &SystemFunctions::randomValue},
        {"$dist_uniform", &SystemFunctions::randomValue},
        {"$dist_normal", &SystemFunctions::randomValue},
        {"$dist_exponential", &SystemFunctions::randomValue},
        {"$dist_poisson", &SystemFunctions::randomValue},
        {"$dist_chi_square", &SystemFunctions::randomValue},
        {"$dist_t", &SystemFunctions::randomValue},
        {"$dist_erlang", &SystemFunctions::randomValue},
        {"$past", &SystemFunctions::past},
        {"$rose", &SystemFunctions::valueChange},
        {"$fell", &SystemFunctions::valueChange},
        {"$stable", &SystemFunctions::valueChange},
        {"$changed", &SystemFunctions::valueChange},
    };
    return table;
}

ir::ExprPtr SystemFunctions::convert(const ast::CallExpression& call, const Env& env) {
    const auto name = call.getSubroutineName();
    // Any system function of constants, such as `$clog2(N)` or `$bits(x)`.
    // ($itor and $rtoi are exact here, unlike the evaluator, which uses doubles.)
    static const std::unordered_set<std::string_view> kNotFolded{
        "$past", "$rose", "$fell", "$stable", "$changed", "$itor", "$rtoi"};
    if (!kNotFolded.contains(name) && TypeConverter::typeToSort(*call.type)) {
        ast::EvalContext evalCtx(ctx_.topInstance());
        if (auto cv = call.eval(evalCtx); cv.isReal() || (cv.isInteger() && !cv.hasUnknown())) {
            return TypeConverter::coerceSort(TypeConverter::constantToIr(cv),
                                             *TypeConverter::typeToSort(*call.type));
        }
    }
    const auto it = handlers().find(name);
    if (it == handlers().end())
        throw ConvertError("unsupported system function: " + std::string(name));
    return (this->*it->second)(std::string(name), call.arguments(), env);
}

ir::ExprPtr SystemFunctions::onlyArg(const std::string& name, Args args, const Env& env) {
    if (args.size() != 1)
        throw ConvertError(name + " expects 1 argument");
    return expr_.convert(*args[0], env);
}

void SystemFunctions::recordClocking(const std::string& name, const ast::Expression& arg) {
    const auto* event = arg.as_if<ast::ClockingEventExpression>();
    if (!event)
        throw ConvertError("unsupported clocking argument in " + name);
    ctx_.clocks().recordClockingEvent(event->timingControl);
}

ir::ExprPtr SystemFunctions::countOnes(const std::string& name, Args args, const Env& env) {
    const ir::ExprPtr a = onlyArg(name, args, env);
    if (!a->sort.isBV())
        throw ConvertError(name + " requires a bit-vector operand");
    const uint32_t w = a->sort.width;
    const ir::Sort intSort = ir::Sort::bv(32, true);
    std::vector<ir::ExprPtr> sums;
    for (uint32_t i = 0; i < w; ++i)
        sums.push_back(TypeConverter::coerceSort(ir::mkExtract(a, i, i), intSort));
    while (sums.size() > 1) { // balanced, so that wide vectors do not nest deeply
        std::vector<ir::ExprPtr> next;
        for (size_t i = 0; i + 1 < sums.size(); i += 2)
            next.push_back(ir::mkExpr(ir::Op::Add, intSort, {sums[i], sums[i + 1]}));
        if (sums.size() % 2 == 1)
            next.push_back(sums.back());
        sums = std::move(next);
    }
    if (name == "$countones")
        return sums[0];
    return ir::mkExpr(name == "$onehot" ? ir::Op::Eq : ir::Op::Le, ir::Sort::boolean(),
                      {sums[0], ir::mkBV(1, 32, /*isSigned=*/true)});
}

/// Never true, because signals have no unknown bits in the model.
ir::ExprPtr SystemFunctions::isUnknown(const std::string& name, Args args, const Env& env) {
    onlyArg(name, args, env);
    ctx_.diag().warnOnce(name + " is always 0 in the 2-state model, so assertions that a signal is "
                                "known do not check anything");
    return ir::mkFalse();
}

ir::ExprPtr SystemFunctions::intToReal(const std::string& name, Args args, const Env& env) {
    const ir::ExprPtr a = onlyArg(name, args, env);
    if (a->sort.isReal())
        return a;
    if (auto c = evalConstInt(a))
        return ir::mkReal(std::to_string(*c) + ".0");
    return ir::mkExpr(ir::Op::IntToReal, ir::Sort::real(), {a});
}

ir::ExprPtr SystemFunctions::realToInt(const std::string& name, Args args, const Env& env) {
    const ir::ExprPtr a = TypeConverter::coerceSort(onlyArg(name, args, env), ir::Sort::real());
    return ir::mkExpr(ir::Op::RealToIntTrunc, ir::Sort::bv(32, true), {a});
}

/// The generator and its distribution are not modelled: any 32-bit value may come out.
ir::ExprPtr SystemFunctions::randomValue(const std::string& name, Args, const Env&) {
    return ctx_.prunableUnknown(name.substr(1), ir::Sort::bv(32, name != "$urandom"), {},
                                name + " is modelled as an arbitrary 32-bit value (sound for "
                                       "assertions; failures and covers may need a value that the "
                                       "distribution never returns); its seed stays unchanged");
}

ir::ExprPtr SystemFunctions::arraySize(const std::string& name, Args args, const Env&) {
    if (args.empty())
        throw ConvertError(name + " expects an array argument");
    const auto& canon = args[0]->type->getCanonicalType();
    if (canon.kind == ast::SymbolKind::DynamicArrayType) {
        if (const auto* nv = args[0]->as_if<ast::ValueExpressionBase>()) {
            if (auto sz = ctx_.findDynamicArraySize(&nv->symbol))
                return ir::mkBV(*sz, 32, /*isSigned=*/true);
        }
        throw ConvertError("cannot statically determine dynamic array size");
    }
    if (canon.kind == ast::SymbolKind::FixedSizeUnpackedArrayType) {
        return ir::mkBV(canon.as<ast::FixedSizeUnpackedArrayType>().range.width(), 32,
                        /*isSigned=*/true);
    }
    if (canon.hasFixedRange())
        return ir::mkBV(canon.getFixedRange().width(), 32, /*isSigned=*/true);
    throw ConvertError("unsupported operand type for " + name);
}

ir::ExprPtr SystemFunctions::changeSign(const std::string& name, Args args, const Env& env) {
    const ir::ExprPtr a = onlyArg(name, args, env);
    if (!a->sort.isBV())
        throw ConvertError(name + " requires a bit-vector operand");
    return TypeConverter::coerceSort(a, ir::Sort::bv(a->sort.width, name == "$signed"));
}

ir::ExprPtr SystemFunctions::past(const std::string& name, Args args, const Env& env) {
    if (args.empty())
        throw ConvertError("$past expects at least 1 argument");
    int64_t ticks = 1;
    if (hasArg(args, 1)) {
        auto t = expr_.evalConstInt(*args[1], env);
        if (!t || *t <= 0)
            throw ConvertError("$past number of ticks must be a positive constant");
        if (*t > 64)
            throw ConvertError("$past number of ticks exceeds maximum supported bound (64)");
        ticks = *t;
    }
    ir::ExprPtr gate;
    if (hasArg(args, 2))
        gate = TypeConverter::toBool(expr_.convert(*args[2], env));
    if (hasArg(args, 3))
        recordClocking(name, *args[3]);
    ir::ExprPtr cur = expr_.convert(*args[0], env);
    for (int64_t i = 0; i < ticks; ++i) {
        auto monId = ctx_.synthesizeMonitor("past", cur->sort, /*init=*/nullptr, nullptr);
        ir::ExprPtr self = ts().ref(monId);
        ts().signals[monId].next = gate ? ir::mkIte(gate, cur, self) : cur;
        cur = self;
    }
    if (gate)
        ctx_.markUsedGatedPast(static_cast<uint32_t>(ticks), gate);
    else
        ctx_.markUsedPast(static_cast<uint32_t>(ticks));
    return cur;
}

ir::ExprPtr SystemFunctions::valueChange(const std::string& name, Args args, const Env& env) {
    if (args.empty())
        throw ConvertError(name + " expects at least 1 argument");
    if (hasArg(args, 1))
        recordClocking(name, *args[1]);
    const ir::ExprPtr cur = expr_.convert(*args[0], env);
    const auto monId = ctx_.synthesizeMonitor("past", cur->sort, /*init=*/nullptr, cur);
    const ir::ExprPtr prev = ts().ref(monId);
    ctx_.markUsedPast();

    if (name == "$stable")
        return ir::mkExpr(ir::Op::Eq, ir::Sort::boolean(), {cur, prev});
    if (name == "$changed")
        return ir::mkExpr(ir::Op::Ne, ir::Sort::boolean(), {cur, prev});

    auto lsbOf = [](const ir::ExprPtr& e) -> ir::ExprPtr {
        if (e->sort.isBV() && e->sort.width > 1)
            return ir::mkExtract(e, 0, 0);
        return TypeConverter::toBool(e);
    };
    ir::ExprPtr curBit = lsbOf(cur);
    ir::ExprPtr prevBit = lsbOf(prev);
    if (name == "$rose")
        return ir::mkAnd(ir::mkNot(prevBit), curBit);
    return ir::mkAnd(prevBit, ir::mkNot(curBit));
}

} // namespace formalrnm::frontend
