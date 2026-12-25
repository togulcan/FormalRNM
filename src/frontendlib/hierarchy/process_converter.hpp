// SPDX-License-Identifier: MIT
//
// Procedural blocks: `always_comb`, `always_ff`, `always`, and `initial`.
#pragma once

#include "ast_converter_base.hpp"
#include "reset_matcher.hpp"
#include "timed_process.hpp"

#include <functional>
#include <string>
#include <vector>

namespace slang::ast {
class ProceduralBlockSymbol;
class SignalEventControl;
class Statement;
class TimingControl;
} // namespace slang::ast

namespace formalrnm::frontend {

class StmtConverter;

class ProcessConverter : public AstConverterBase {
public:
    ProcessConverter(ConvertContext& ctx, StmtConverter& stmt) :
        AstConverterBase(ctx), stmt_(stmt), resets_(ctx) {}

    void convert(const slang::ast::ProceduralBlockSymbol& proc);

private:
    using EventList = std::vector<const slang::ast::SignalEventControl*>;
    using UpdateFn = std::function<void(ir::SignalId, const ir::ExprPtr&)>;

    /// What a process does at time 0.
    struct StartCode {
        TimedProcess::Segment start{};
        TimedProcess::Segment settledChecks{}; ///< See `TimedProcess::onlyChecksSettledValues`.
        bool isTimed = false;                  ///< The process goes on after a delay.
    };
    /// An assignment at time 0.
    struct Update {
        EnvKey key;
        ir::SignalId id = 0;
        ir::ExprPtr value;
        ir::ExprPtr before; ///< For `<=`: the value that all code at time 0 still reads.
    };
    using Updates = std::vector<Update>;

    /// An asynchronous reset, and the statement that runs while it is active.
    struct AsyncReset {
        const slang::ast::Statement* branch = nullptr;
        ir::SignalId sigId = 0;
        bool activeHigh = true;
    };
    /// A signal edge in the sensitivity list of a block in single-clock mode.
    struct Edge {
        ir::SignalId sigId = 0;
        bool isPosEdge = true;
    };

    /// Returns the variables that the block drives.
    std::vector<ir::SignalId> convertCombinational(const slang::ast::Statement& body,
                                                   const std::string& loc);
    /// `always @(a, b, c)`: combinational if the results depend on nothing but the listed signals.
    void convertLevelSensitive(const slang::ast::Statement& body, const EventList& events,
                               const std::string& loc);
    /// Executes code at time 0, where assignments give initial values.
    void convertInitial(const StartCode& code, const std::string& loc);
    /// Replaces the variables that a block assigns by the values they have before it runs.
    void readOldValues(Updates& updates, size_t firstProperty);
    ir::ExprPtr valueBeforeStart(const EnvKey& key, ir::SignalId id);
    /// A process with delays.
    void convertTimed(const TimedProcess& process);
    void convertSteps(const TimedProcess& process);
    void convertSequential(const slang::ast::Statement& body, bool isAlwaysFF,
                           const std::string& loc);
    /// Single-clock mode: one clock edge, optionally with one asynchronous reset edge.
    void convertClocked(const slang::ast::Statement& body, const EventList& events,
                        const std::string& eventLoc, const std::string& loc);
    /// Multi-clock mode: any list of edge or level-sensitive events.
    void convertMultiClock(const slang::ast::Statement& body, const EventList& events,
                           const std::string& loc);

    static EventList signalEvents(const slang::ast::TimingControl& timing, const std::string& loc);
    /// Finds out which of two edges is the clock; the other one is the reset.
    Edge selectClock(const slang::ast::Statement& body, const Edge& a, const Edge& b,
                     const std::string& loc, AsyncReset& asyncReset) const;

    /// Converts reset branches and then the whole body of a clocked block.
    void convertRegisters(const slang::ast::Statement& body, const AsyncReset& asyncReset,
                          const std::string& loc);
    /// Converts one branch in isolation (e.g. a reset branch, for initial values).
    void convertBranchUpdates(const slang::ast::Statement& branch, const UpdateFn& bindFn);
    /// Executes clocked code from its start, and calls `bindFn` with the final value of every
    /// module-level variable that it wrote.
    void executeClocked(const slang::ast::Statement& stmt, const UpdateFn& bindFn);

    StmtConverter& stmt_;
    ResetMatcher resets_;
};

} // namespace formalrnm::frontend
