// SPDX-License-Identifier: MIT
//
// Assignments to variables, members, and (dynamically selected) elements.
#pragma once

#include "ast_converter_base.hpp"
#include "exec_state.hpp"
#include "path_resolver.hpp"

#include <vector>

namespace slang::ast {
class Expression;
} // namespace slang::ast

namespace formalrnm::frontend {

class ExprConverter;

/// `blockingEnv` provides the values that indices and unassigned bits are read from; the result
/// goes to `targetEnv`, which is the same object for a blocking assignment.
class TargetWriter : public AstConverterBase {
public:
    TargetWriter(ConvertContext& ctx, ExprConverter& expr, ProcessState& process) :
        AstConverterBase(ctx), expr_(expr), process_(process) {}

    void write(const slang::ast::Expression& lhs, const ir::ExprPtr& rhs, Env& blockingEnv,
               Env& targetEnv);
    void writeAggregate(const slang::ast::Expression& lhs, const LeafValueList& values,
                        Env& blockingEnv, Env& targetEnv);

private:
    void writePart(const TargetPart& part, Env& blockingEnv, Env& targetEnv);
    /// Writes to a target with indices computed at run time: every element that they may denote
    /// takes the new value if it is selected.
    void writeDynamic(const slang::ast::Expression& lhs, const LeafValueList& values,
                      Env& blockingEnv, Env& targetEnv);
    void writeDynamicSlices(const EnvKey& key, const std::vector<const DynamicTarget*>& slices,
                            const ir::ExprPtr& value, Env& blockingEnv, Env& targetEnv);
    /// The value that bits or elements which this assignment leaves alone keep.
    ir::ExprPtr currentValue(const EnvKey& key, const Env& blockingEnv, const Env& targetEnv);
    void checkWrite(const EnvKey& key, const Env& targetEnv) const;

    ExprConverter& expr_;
    ProcessState& process_;
};

} // namespace formalrnm::frontend
