// SPDX-License-Identifier: MIT
//
// Combines all drivers of each net once the whole hierarchy is converted.
#pragma once

#include "ast_converter_base.hpp"

namespace formalrnm::frontend {

class SubroutineConverter;

class NetResolver : public AstConverterBase {
public:
    NetResolver(ConvertContext& ctx, SubroutineConverter& subroutines) :
        AstConverterBase(ctx), subroutines_(subroutines) {}

    void resolve();

private:
    LeafValueList combineDrivers(const NetDrivers::Group& group);
    /// Built-in resolution of `wand`, `wor` and their `tri` equivalents.
    LeafValueList combineWired(const NetDrivers::Group& group) const;
    /// Makes the signals of a child's `inout` port read the net that they are connected to.
    void connectInOutPorts();

    SubroutineConverter& subroutines_;
};

} // namespace formalrnm::frontend
