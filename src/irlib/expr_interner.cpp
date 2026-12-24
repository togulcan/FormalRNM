// SPDX-License-Identifier: MIT
#include "expr_interner.hpp"

#include "bit_ops.hpp"

#include <functional>
#include <utility>

namespace formalrnm::ir {

namespace {

size_t hashCombine(size_t seed, size_t v) noexcept {
    return seed ^ (v + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2));
}

} // namespace

size_t ExprInterner::NodeKeyHash::operator()(const NodeKey& k) const noexcept {
    size_t h = std::hash<uint8_t>{}(static_cast<uint8_t>(k.op));
    h = hashCombine(h, std::hash<uint8_t>{}(static_cast<uint8_t>(k.sort.kind)));
    h = hashCombine(h, std::hash<uint32_t>{}(k.sort.width));
    h = hashCombine(h, std::hash<bool>{}(k.sort.isSigned));
    h = hashCombine(h, std::hash<size_t>{}(k.payload.index()));

    if (const auto* bits = std::get_if<std::vector<bool>>(&k.payload)) {
        h = hashCombine(h, std::hash<std::vector<bool>>{}(*bits));
    } else if (const auto* text = std::get_if<std::string>(&k.payload)) {
        h = hashCombine(h, std::hash<std::string>{}(*text));
    } else if (const auto* var = std::get_if<SignalId>(&k.payload)) {
        h = hashCombine(h, std::hash<SignalId>{}(*var));
    } else if (const auto* sl = std::get_if<SliceRange>(&k.payload)) {
        h = hashCombine(h, std::hash<uint32_t>{}(sl->hi));
        h = hashCombine(h, std::hash<uint32_t>{}(sl->lo));
    }

    for (const Expr* a : k.args)
        h = hashCombine(h, std::hash<const Expr*>{}(a));
    return h;
}

ExprPtr ExprInterner::make(Op op, Sort sort, std::vector<ExprPtr> args, Expr::Payload payload) {
    NodeKey key;
    key.op = op;
    key.sort = sort;
    key.payload = std::move(payload);
    key.args.reserve(args.size());
    for (const auto& a : args)
        key.args.push_back(a.get());

    if (auto it = table_.find(key); it != table_.end())
        return it->second;

    auto node = std::make_shared<Expr>();
    node->op = op;
    node->sort = sort;
    node->args = std::move(args);
    node->payload = key.payload;
    table_.emplace(std::move(key), node);
    return node;
}

ExprPtr ExprInterner::intern(const ExprPtr& e) {
    roots_.push_back(e);
    return internNode(e);
}

ExprPtr ExprInterner::internNode(const ExprPtr& e) {
    if (!e)
        return nullptr;
    if (auto it = visited_.find(e.get()); it != visited_.end())
        return it->second;

    std::vector<ExprPtr> newArgs;
    newArgs.reserve(e->args.size());
    for (const auto& a : e->args)
        newArgs.push_back(internNode(a));

    ExprPtr canonical = make(e->op, e->sort, std::move(newArgs), e->payload);
    visited_.emplace(e.get(), canonical);
    return canonical;
}

ExprPtr ExprInterner::makeBV(std::vector<bool> bitsLsbFirst, bool isSigned) {
    Sort s = Sort::bv(static_cast<uint32_t>(bitsLsbFirst.size()), isSigned);
    return make(Op::ConstBV, s, {}, std::move(bitsLsbFirst));
}

ExprPtr ExprInterner::makeBV(uint64_t value, uint32_t width, bool isSigned) {
    return makeBV(u64ToBV(value, width), isSigned);
}

ExprPtr ExprInterner::makeReal(std::string text) {
    return make(Op::ConstReal, Sort::real(), {}, std::move(text));
}

ExprPtr ExprInterner::makeVar(SignalId id, Sort sort) {
    return make(Op::Var, sort, {}, id);
}

ExprPtr ExprInterner::makeExtract(ExprPtr a, uint32_t hi, uint32_t lo) {
    return make(Op::Extract, Sort::bv(hi - lo + 1, false), {std::move(a)}, SliceRange{hi, lo});
}

} // namespace formalrnm::ir
