// SPDX-License-Identifier: MIT
#include "timed_process.hpp"

#include "convert.hpp"

#include <slang/ast/ASTVisitor.h>
#include <slang/ast/EvalContext.h>
#include <slang/ast/TimingControl.h>
#include <slang/ast/expressions/AssignmentExpressions.h>
#include <slang/ast/expressions/CallExpression.h>
#include <slang/ast/expressions/MiscExpressions.h>
#include <slang/ast/expressions/OperatorExpressions.h>
#include <slang/ast/statements/LoopStatements.h>
#include <slang/ast/statements/MiscStatements.h>
#include <slang/ast/symbols/BlockSymbols.h>
#include <slang/ast/symbols/VariableSymbols.h>
#include <slang/ast/types/Type.h>
#include <slang/numeric/Time.h>

#include <algorithm>
#include <cmath>

namespace formalrnm::frontend {

namespace ast = slang::ast;

namespace {

/// More than an hour, in femtoseconds. It fits in 64 bits.
constexpr double kMaxDelay = 4e18;

bool isDelay(const ast::TimingControl& timing) {
    return timing.kind == ast::TimingControlKind::Delay ||
           timing.kind == ast::TimingControlKind::OneStepDelay;
}

/// Finds out whether a statement takes time.
class TimingFinder : public ast::ASTVisitor<TimingFinder, ast::VisitFlags::Statements> {
public:
    void handle(const ast::TimedStatement& stmt) {
        hasDelay = hasDelay || isDelay(stmt.timing);
        hasTiming = true;
        visitDefault(stmt);
    }

    bool hasDelay = false;
    bool hasTiming = false; ///< A delay or an event control.
};

TimingFinder findTiming(const ast::Statement& stmt) {
    TimingFinder finder;
    stmt.visit(finder);
    return finder;
}

/// Finds out whether a statement may change a variable.
class SideEffectFinder : public ast::ASTVisitor<SideEffectFinder, ast::VisitFlags::AllGood> {
public:
    void handle(const ast::AssignmentExpression& expr) {
        found = true;
        isLate = isLate || expr.isNonBlocking();
    }
    void handle(const ast::UnaryExpression& expr) {
        found = found || ast::OpInfo::isLValue(expr.op);
        visitDefault(expr);
    }
    void handle(const ast::CallExpression& call) {
        found = found || (!call.isSystemCall() && call.type->isVoid());
        visitDefault(call);
    }

    bool found = false;
    bool isLate = false; ///< A non-blocking assignment, whose value is not visible at once.
};

SideEffectFinder findSideEffects(const TimedProcess::Segment& code) {
    SideEffectFinder finder;
    for (const auto& item : code)
        item.stmt->visit(finder);
    return finder;
}

const ast::CallExpression* asFinish(const ast::Statement& stmt) {
    const auto* expr = stmt.as_if<ast::ExpressionStatement>();
    const auto* call = expr ? expr->expr.as_if<ast::CallExpression>() : nullptr;
    if (!call || !call->isSystemCall())
        return nullptr;
    const auto name = call->getSubroutineName();
    return name == "$finish" || name == "$stop" ? call : nullptr;
}

uint64_t femtosecondsPer(const slang::TimeScaleValue& value) {
    auto out = static_cast<uint64_t>(value.magnitude);
    for (auto unit = static_cast<int>(value.unit);
         unit < static_cast<int>(slang::TimeUnit::Femtoseconds); ++unit)
        out *= 1000;
    return out;
}

const ast::Symbol* namedValue(const ast::Expression& expr) {
    const auto* value = expr.as_if<ast::ValueExpressionBase>();
    return value ? &value->symbol : nullptr;
}

} // namespace

// --- Queries --------------------------------------------------------------------

bool TimedProcess::onlyChecksSettledValues() const {
    if (loopStart || finishes || findSideEffects(start).isLate)
        return false;
    return std::ranges::all_of(steps, [&](const Step& step) {
        return step.delay <= precision && !findSideEffects(step.body).found;
    });
}

std::optional<ir::SignalId> TimedProcess::generatedClock(const ConvertContext& ctx) const {
    if (!loopStart)
        return std::nullopt;
    const ast::Symbol* clock = nullptr;
    bool value = false;
    bool isGenerator = true;
    const auto run = [&](const Segment& segment) {
        // More than one assignment could make a pulse of zero width.
        const auto* stmt = segment.size() == 1
                               ? segment.front().stmt->as_if<ast::ExpressionStatement>()
                               : nullptr;
        const auto* assign = stmt ? stmt->expr.as_if<ast::AssignmentExpression>() : nullptr;
        const auto* target = assign ? namedValue(assign->left()) : nullptr;
        if (!target || assign->isCompound() || assign->timingControl ||
            (clock && target != clock)) {
            isGenerator = isGenerator && segment.empty();
            return;
        }
        clock = target;
        const auto* unary = assign->right().as_if<ast::UnaryExpression>();
        const bool inverts = unary && (unary->op == ast::UnaryOperator::BitwiseNot ||
                                       unary->op == ast::UnaryOperator::LogicalNot);
        if (inverts && namedValue(unary->operand()) == clock)
            value = !value;
        else if (const auto constant = ctx.evalConstInt(assign->right()))
            value = (*constant & 1) != 0;
        else
            isGenerator = false;
    };
    run(start);
    for (const auto& step : steps)
        run(step.body);
    // The first pass has brought the clock to the value that it has whenever the loop starts.
    bool toggles = false;
    for (size_t i = *loopStart; i < steps.size(); ++i) {
        const bool before = value;
        run(steps[i].body);
        toggles = toggles || value != before;
    }
    if (!isGenerator || !toggles)
        return std::nullopt;
    const auto id = ctx.findSignal(clock);
    const bool isBit = id && ctx.ts().signals[*id].sort == ir::Sort::bv(1);
    return isBit ? id : std::nullopt;
}

// --- Construction ---------------------------------------------------------------

bool TimedProcessBuilder::applies(const ast::ProceduralBlockSymbol& proc) {
    const ast::Statement& body = proc.getBody();
    if (proc.procedureKind == ast::ProceduralBlockKind::Always) {
        const auto* timed = body.as_if<ast::TimedStatement>();
        if (timed && !isDelay(timed->timing))
            return false;
    } else if (proc.procedureKind != ast::ProceduralBlockKind::Initial) {
        return false;
    }
    return findTiming(body).hasDelay;
}

TimedProcess TimedProcessBuilder::build(const ast::ProceduralBlockSymbol& proc) {
    const auto scale =
        proc.getParentScope()->getTimeScale().value_or(slang::TimeScale{});
    process_ = {};
    process_.location = ctx_.locString(proc.location);
    process_.precision = femtosecondsPer(scale.precision);
    timeUnit_ = femtosecondsPer(scale.base);
    ended_ = false;

    if (proc.procedureKind == ast::ProceduralBlockKind::Always)
        addForever(proc.getBody(), {});
    else
        add(proc.getBody(), {});

    if (!process_.onlyChecksSettledValues()) {
        for (const auto& step : process_.steps) {
            if (step.delay == 0) {
                throw ConvertError("a delay of zero" + atLocation(step.location) +
                                   " (after rounding to the time precision) is not supported");
            }
        }
    }
    return std::move(process_);
}

TimedProcess::Segment& TimedProcessBuilder::current() {
    return process_.steps.empty() ? process_.start : process_.steps.back().body;
}

void TimedProcessBuilder::add(const ast::Statement& stmt, const std::string& label) {
    if (ended_ || stmt.kind == ast::StatementKind::Empty)
        return;
    const std::string at = ctx_.diag().at(stmt.sourceRange.start());
    if (asFinish(stmt)) {
        if (process_.steps.empty())
            throw ConvertError("$finish at time 0" + at + " is not supported");
        process_.finishes = true;
        ended_ = true;
        return;
    }
    if (const auto* list = stmt.as_if<ast::StatementList>()) {
        for (const auto* child : list->list) {
            if (child)
                add(*child, label);
        }
        return;
    }
    if (const auto* block = stmt.as_if<ast::BlockStatement>();
        block && block->blockKind == ast::StatementBlockKind::Sequential) {
        const bool isNamed = block->blockSymbol && !block->blockSymbol->name.empty();
        add(block->body, isNamed ? std::string(block->blockSymbol->name) : label);
        return;
    }
    if (const auto* loop = stmt.as_if<ast::ForeverLoopStatement>()) {
        addForever(loop->body, label);
        return;
    }
    if (const auto* decl = stmt.as_if<ast::VariableDeclStatement>())
        process_.locals.push_back(&decl->symbol);
    if (!findTiming(stmt).hasTiming) {
        current().push_back({&stmt, label});
        return;
    }
    if (const auto* timed = stmt.as_if<ast::TimedStatement>()) {
        if (!isDelay(timed->timing)) {
            throw ConvertError("an event control (@) in a process with timing/delay control "
                               "(#delay)" + at + " is not supported");
        }
        addDelay(timed->timing);
        add(timed->stmt, label);
        return;
    }
    if (const auto* loop = stmt.as_if<ast::RepeatLoopStatement>()) {
        addRepeat(*loop, label);
        return;
    }
    throw ConvertError("timing/delay control inside a conditional statement, `for` or `while` "
                       "loop, or fork" + at + " is not supported (use `repeat` or `forever`)");
}

void TimedProcessBuilder::addRepeat(const ast::RepeatLoopStatement& loop,
                                    const std::string& label) {
    const std::string at = ctx_.diag().at(loop.sourceRange.start());
    const auto count = ctx_.evalConstInt(loop.count);
    if (!count)
        throw ConvertError("a `repeat` loop with delays" + at + " needs a constant count");
    const uint32_t limit = ctx_.options().maxLoopIterations;
    if (*count > limit) {
        throw ConvertError("repeat loop" + at + " exceeded maximum static unroll limit (" +
                           std::to_string(limit) +
                           " iterations; configurable via max_loop_iterations)");
    }
    for (int64_t i = 0; i < *count; ++i)
        add(loop.body, label);
}

void TimedProcessBuilder::addForever(const ast::Statement& body, const std::string& label) {
    const size_t firstStep = process_.steps.size();
    const auto firstItem = static_cast<std::ptrdiff_t>(current().size());
    add(body, label);
    if (ended_)
        return; // it finishes, or an inner loop runs forever
    if (process_.steps.size() == firstStep) {
        throw ConvertError("a loop without a delay" + ctx_.diag().at(body.sourceRange.start()) +
                           " never ends");
    }
    // What precedes the first delay in the body also follows the last one.
    const auto& before = firstStep == 0 ? process_.start : process_.steps[firstStep - 1].body;
    const TimedProcess::Segment head(before.begin() + firstItem, before.end());
    auto& last = process_.steps.back().body;
    last.insert(last.end(), head.begin(), head.end());
    process_.loopStart = firstStep;
    ended_ = true;
}

void TimedProcessBuilder::addDelay(const ast::TimingControl& timing) {
    const auto* delay = timing.as_if<ast::DelayControl>();
    process_.steps.push_back({
        .delay = delay ? femtoseconds(delay->expr) : process_.precision,
        .location = ctx_.locString(timing.sourceRange.start()),
        .body = {},
    });
}

uint64_t TimedProcessBuilder::femtoseconds(const ast::Expression& delay) const {
    const std::string at = ctx_.diag().at(delay.sourceRange.start());
    ast::EvalContext evalCtx(ctx_.topInstance());
    const auto value = delay.eval(evalCtx);
    double units = 0;
    if (value.isInteger() && !value.integer().hasUnknown())
        units = value.integer().toDouble();
    else if (value.isReal())
        units = value.real();
    else if (value.isShortReal())
        units = value.shortReal();
    else
        throw ConvertError("the delay" + at + " is not a constant number");
    if (units < 0)
        throw ConvertError("negative delay" + at);
    if (!(units * static_cast<double>(timeUnit_) < kMaxDelay))
        throw ConvertError("the delay" + at + " is too long");
    const auto stepsPerUnit = static_cast<double>(timeUnit_ / process_.precision);
    return static_cast<uint64_t>(std::llround(units * stepsPerUnit)) * process_.precision;
}

} // namespace formalrnm::frontend
