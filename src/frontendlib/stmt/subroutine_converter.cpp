// SPDX-License-Identifier: MIT
#include "subroutine_converter.hpp"

#include "convert.hpp"
#include "expr_converter.hpp"
#include "stmt_converter.hpp"
#include "target_writer.hpp"
#include "type_converter.hpp"

#include <slang/ast/ASTVisitor.h>
#include <slang/ast/expressions/AssignmentExpressions.h>
#include <slang/ast/expressions/CallExpression.h>
#include <slang/ast/expressions/MiscExpressions.h>
#include <slang/ast/symbols/SubroutineSymbols.h>
#include <slang/ast/symbols/VariableSymbols.h>
#include <slang/ast/types/AllTypes.h>
#include <slang/ast/types/Type.h>

#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <variant>

namespace formalrnm::frontend {

namespace ast = slang::ast;

namespace {

/// Finds a variable declared outside of a task that the task reads directly.
class OuterReadFinder : public ast::ASTVisitor<OuterReadFinder, ast::VisitFlags::AllGood> {
public:
    explicit OuterReadFinder(const ConvertContext& ctx) : ctx_(ctx) {}

    void handle(const ast::ValueExpressionBase& expr) {
        if (!found && ctx_.findSignal(&expr.symbol))
            found = &expr.symbol;
    }
    void handle(const ast::AssignmentExpression& expr) {
        // A plain target is written, not read.
        if (expr.isCompound() || !ast::ValueExpressionBase::isKind(expr.left().kind))
            expr.left().visit(*this);
        expr.right().visit(*this);
    }

    const ast::Symbol* found = nullptr;

private:
    const ConvertContext& ctx_;
};

/// An argument of a task or void function, and where its value comes from and goes to.
struct Argument {
    const ast::FormalArgumentSymbol& formal;
    const ast::Expression* output = nullptr; ///< Null for inputs.
    LeafValueList input;

    bool isInput() const { return formal.direction != ast::ArgumentDirection::Out; }
};

} // namespace

void SubroutineConverter::checkCallDepth(const std::string& what,
                                         const ast::SubroutineSymbol& sub) const {
    const uint32_t limit = ctx_.options().maxInlineDepth;
    if (process_.callDepth >= limit) {
        throw ConvertError(what + " exceeded maximum inline depth (" + std::to_string(limit) +
                           "; configurable via max_inline_depth): " + std::string(sub.name));
    }
}

void SubroutineConverter::bindArgument(const ast::Symbol& formal, const ast::Type& type,
                                       const LeafValueList& values,
                                       const ast::SubroutineSymbol& sub, Env& env) {
    const auto leaves = TypeConverter::flattenLeaves(type);
    if (leaves.size() != values.size())
        throw ConvertError("argument shape mismatch in call to: " + std::string(sub.name));
    for (size_t k = 0; k < leaves.size(); ++k) {
        env[EnvKey{&formal, leaves[k].suffix}] =
            TypeConverter::coerceSort(values[k].second, leaves[k].sort);
    }
}

void SubroutineConverter::bindUnassigned(const ast::Symbol& var, const ast::Type& type,
                                         bool isStatic, Env& env) {
    // A static variable holds whatever an earlier execution left in it, an automatic one its
    // default: 0 for `real` and 2-state types, X otherwise.
    for (const auto& leaf : TypeConverter::flattenLeaves(type)) {
        env[EnvKey{&var, leaf.suffix}] =
            isStatic || leaf.fourState ? ctx_.uninitializedLocal(var, leaf.suffix, leaf.sort)
                                       : TypeConverter::defaultZero(leaf.sort);
    }
}

LeafValueList SubroutineConverter::executeFunctionBody(const ast::SubroutineSymbol& sub,
                                                       Env& fnEnv) {
    const auto retLeaves = TypeConverter::flattenLeaves(sub.getReturnType());
    if (retLeaves.empty())
        throw ConvertError("unsupported return type in function: " + std::string(sub.name));

    if (sub.returnValVar) {
        bindUnassigned(*sub.returnValVar, sub.getReturnType(),
                       sub.defaultLifetime == ast::VariableLifetime::Static, fnEnv);
    }

    ReturnState ret;
    ret.value.reserve(retLeaves.size());
    for (const auto& leaf : retLeaves)
        ret.value.emplace_back(leaf.suffix, TypeConverter::defaultZero(leaf.sort));

    Env noNba;
    const ScopedValue<Region> region(process_.region, Region::Function);
    const ScopedValue<const Env*> pending(process_.pendingNba, nullptr);
    const ScopedValue<uint32_t> depth(process_.callDepth, process_.callDepth + 1);
    // Immediate assertions in the body apply only if the call is executed.
    stmt_.convert(sub.getBody(),
                  {fnEnv, noNba, ctx_.pathCond(), /*isSequential=*/false, &ret});

    LeafValueList result;
    result.reserve(retLeaves.size());
    for (size_t i = 0; i < retLeaves.size(); ++i) {
        ir::ExprPtr fallback = ret.value[i].second;
        if (sub.returnValVar) {
            // A function may also assign its result to its own name.
            if (auto it = fnEnv.find({sub.returnValVar, retLeaves[i].suffix}); it != fnEnv.end())
                fallback = it->second;
        }
        result.emplace_back(retLeaves[i].suffix,
                            ir::mkIte(ret.returned, ret.value[i].second, fallback));
    }
    return result;
}

LeafValueList SubroutineConverter::inlineCall(const ast::SubroutineSymbol& sub,
                                              const std::vector<LeafValueList>& argValues,
                                              const Env& callerEnv) {
    if (sub.subroutineKind != ast::SubroutineKind::Function)
        throw ConvertError("only user-defined functions are supported (not tasks): " +
                           std::string(sub.name));
    if (sub.hasOutputArgs())
        throw ConvertError("functions with output/inout/ref arguments are not supported: " +
                           std::string(sub.name));
    checkCallDepth("recursive function call", sub);

    const auto formals = sub.getArguments();
    if (formals.size() != argValues.size())
        throw ConvertError("argument count mismatch in call to function: " +
                           std::string(sub.name));
    Env fnEnv = callerEnv;
    for (size_t i = 0; i < formals.size(); ++i)
        bindArgument(*formals[i], formals[i]->getType(), argValues[i], sub, fnEnv);
    return executeFunctionBody(sub, fnEnv);
}

LeafValueList SubroutineConverter::resolveDrivers(const ast::SubroutineSymbol& resolver,
                                                  const std::vector<LeafValueList>& driverValues) {
    if (resolver.subroutineKind != ast::SubroutineKind::Function)
        throw ConvertError("nettype resolution routine must be a function: " +
                           std::string(resolver.name));
    if (resolver.hasOutputArgs())
        throw ConvertError("nettype resolution function cannot have output/inout/ref arguments: " +
                           std::string(resolver.name));
    checkCallDepth("resolution function", resolver);

    const auto formalArgs = resolver.getArguments();
    if (formalArgs.size() != 1)
        throw ConvertError("nettype resolution function must take 1 dynamic array argument: " +
                           std::string(resolver.name));

    const auto* formal = formalArgs[0];
    const auto& argCanon = formal->getType().getCanonicalType();
    if (argCanon.kind != ast::SymbolKind::DynamicArrayType)
        throw ConvertError("nettype resolution function argument must be a dynamic array: " +
                           std::string(resolver.name));

    const auto& elemType = argCanon.as<ast::DynamicArrayType>().elementType;
    auto elemLeaves = TypeConverter::flattenLeaves(elemType);
    if (elemLeaves.empty())
        throw ConvertError("unsupported nettype element type in resolution function: " +
                           std::string(resolver.name));

    Env fnEnv;
    for (size_t d = 0; d < driverValues.size(); ++d) {
        if (driverValues[d].size() != elemLeaves.size())
            throw ConvertError("driver value shape mismatch for resolution function: " +
                               std::string(resolver.name));
        AggregatePath elemPrefix;
        elemPrefix.pushIndex(static_cast<int32_t>(d));
        for (size_t k = 0; k < elemLeaves.size(); ++k) {
            fnEnv[EnvKey{formal, elemPrefix.concat(elemLeaves[k].suffix)}] =
                TypeConverter::coerceSort(driverValues[d][k].second, elemLeaves[k].sort);
        }
    }

    const ConvertContext::DynamicArrayScope dynScope(ctx_, formal,
                                                     static_cast<uint32_t>(driverValues.size()));
    return executeFunctionBody(resolver, fnEnv);
}

void SubroutineConverter::warnAboutOuterReads(const ast::SubroutineSymbol& task) {
    OuterReadFinder reads(ctx_);
    task.getBody().visit(reads);
    if (!reads.found)
        return;
    ctx_.diag().warn("task '" + std::string(task.name) + "' reads '" +
                     std::string(reads.found->name) +
                     "', but a combinational block is not sensitive to variables read "
                     "inside a task (IEEE 1800 9.2.2.2.1); simulators may keep an old "
                     "value where FormalRNM updates it");
}

void SubroutineConverter::convertCallStatement(const ast::CallExpression& call,
                                               const ExecState& state) {
    if (call.isSystemCall()) {
        // Output during simulation has no effect on the design.
        static const std::unordered_set<std::string_view> kIgnored{
            "$display", "$write", "$strobe", "$monitor", "$info", "$warning"};
        if (kIgnored.contains(call.getSubroutineName()))
            return;
        throw ConvertError("unsupported system task: " + std::string(call.getSubroutineName()));
    }
    const auto* subPtr = std::get<const ast::SubroutineSymbol*>(call.subroutine);
    if (!subPtr)
        throw ConvertError("invalid subroutine call target");
    const auto& sub = *subPtr;
    const bool isTask = sub.subroutineKind == ast::SubroutineKind::Task;
    if (!isTask && !sub.getReturnType().isVoid())
        throw ConvertError("the result of function '" + std::string(sub.name) + "' is not used");
    checkCallDepth("recursive call", sub);
    const ScopedValue<uint32_t> depth(process_.callDepth, process_.callDepth + 1);
    if (isTask && process_.region == Region::Combinational)
        warnAboutOuterReads(sub);

    const auto formals = sub.getArguments();
    const auto actuals = call.arguments();
    if (formals.size() != actuals.size())
        throw ConvertError("argument count mismatch in call to: " + std::string(sub.name));

    // Evaluate all inputs before any formal argument changes: a recursive call reads them.
    std::vector<Argument> args;
    args.reserve(formals.size());
    for (size_t i = 0; i < formals.size(); ++i) {
        Argument arg{*formals[i], nullptr, {}};
        const auto dir = arg.formal.direction;
        if (dir == ast::ArgumentDirection::Ref)
            throw ConvertError("ref arguments are not supported: " + std::string(sub.name));
        if (dir != ast::ArgumentDirection::In) {
            // slang passes `lhs = <EmptyArgument>` for output and inout arguments.
            const auto* assign = actuals[i]->as_if<ast::AssignmentExpression>();
            if (!assign)
                throw ConvertError("unsupported output argument in call to: " +
                                   std::string(sub.name));
            arg.output = &assign->left();
        }
        if (arg.isInput())
            arg.input = expr_.convertAggregate(arg.output ? *arg.output : *actuals[i],
                                               state.blocking);
        args.push_back(std::move(arg));
    }
    const bool isStatic = sub.defaultLifetime == ast::VariableLifetime::Static;
    for (const auto& arg : args) {
        if (arg.isInput())
            bindArgument(arg.formal, arg.formal.getType(), arg.input, sub, state.blocking);
        else
            bindUnassigned(arg.formal, arg.formal.getType(), isStatic, state.blocking);
    }

    ReturnState ret;
    stmt_.convert(sub.getBody(),
                  {state.blocking, state.nba, ctx_.pathCond(), state.isSequential, &ret});

    for (const auto& arg : args) {
        LeafValueList result;
        for (const auto& leaf : TypeConverter::flattenLeaves(arg.formal.getType())) {
            const EnvKey key{&arg.formal, leaf.suffix};
            result.emplace_back(leaf.suffix, state.blocking.at(key));
            state.blocking.erase(key);
        }
        if (arg.output)
            targets_.writeAggregate(*arg.output, result, state.blocking, state.blocking);
    }
}

} // namespace formalrnm::frontend
