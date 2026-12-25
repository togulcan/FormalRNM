// SPDX-License-Identifier: MIT
//
// Splits a process that contains delays into the steps between them.
#pragma once

#include "convert_context.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace slang::ast {
class DelayControl;
class Expression;
class ProceduralBlockSymbol;
class RepeatLoopStatement;
class Statement;
class TimingControl;
class VariableSymbol;
} // namespace slang::ast

namespace formalrnm::frontend {

/// `initial begin A; #5 B; forever #2 C; end` runs A at time 0, then B after 5 time units, and
/// then C every 2 time units.
struct TimedProcess {
    struct Item {
        const slang::ast::Statement* stmt = nullptr;
        std::string label; ///< Name of the enclosing block, for assertions without a name.
    };
    using Segment = std::vector<Item>;

    struct Step {
        uint64_t delay = 0; ///< In femtoseconds, rounded to the time precision.
        std::string location;
        Segment body;
    };

    Segment start; ///< Runs at time 0.
    std::vector<Step> steps;
    std::optional<size_t> loopStart; ///< The step that follows the last one, if any does.
    bool finishes = false;           ///< `$finish` follows the last step.
    uint64_t precision = 1;          ///< Femtoseconds.
    /// Variables declared in the blocks that were split. They live longer than one step.
    std::vector<const slang::ast::VariableSymbol*> locals;
    std::string location;

    /// True for `initial begin A; #1step; assert (x); end`, which checks x once everything at
    /// time 0 has settled: nothing can happen before the delay ends, and nothing is assigned
    /// after it.
    bool onlyChecksSettledValues() const;
    /// The clock that `always #5 clk = ~clk` and the like generate, if this process does just that.
    std::optional<ir::SignalId> generatedClock(const ConvertContext& ctx) const;
};

class TimedProcessBuilder {
public:
    explicit TimedProcessBuilder(const ConvertContext& ctx) : ctx_(ctx) {}

    /// True if the block waits for a delay somewhere, and not for an event at its start.
    static bool applies(const slang::ast::ProceduralBlockSymbol& proc);
    TimedProcess build(const slang::ast::ProceduralBlockSymbol& proc);

private:
    void add(const slang::ast::Statement& stmt, const std::string& label);
    void addRepeat(const slang::ast::RepeatLoopStatement& loop, const std::string& label);
    void addForever(const slang::ast::Statement& body, const std::string& label);
    void addDelay(const slang::ast::TimingControl& timing);
    uint64_t femtoseconds(const slang::ast::Expression& delay) const;
    /// What runs after the last delay so far.
    TimedProcess::Segment& current();

    const ConvertContext& ctx_;
    TimedProcess process_;
    uint64_t timeUnit_ = 1; ///< Femtoseconds.
    bool ended_ = false;    ///< The code that follows is unreachable.
};

} // namespace formalrnm::frontend
