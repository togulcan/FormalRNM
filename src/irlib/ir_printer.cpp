// SPDX-License-Identifier: MIT
#include "ir_printer.hpp"

#include "expr_visitor.hpp"

#include <algorithm>
#include <limits>
#include <sstream>
#include <unordered_map>
#include <vector>

namespace formalrnm::ir {

IrPrinter::IrPrinter(const TransitionSystem& ts) : ts_(ts) {}

const char* IrPrinter::opName(Op op) {
    switch (op) {
        case Op::ConstBV: return "const";
        case Op::ConstReal: return "real";
        case Op::Var: return "var";
        case Op::BitNot: return "~";
        case Op::Neg: return "-";
        case Op::LogNot: return "!";
        case Op::RedAnd: return "&";
        case Op::RedOr: return "|";
        case Op::RedXor: return "^";
        case Op::Add: return "+";
        case Op::Sub: return "-";
        case Op::Mul: return "*";
        case Op::Div: return "/";
        case Op::Mod: return "%";
        case Op::BitAnd: return "&";
        case Op::BitOr: return "|";
        case Op::BitXor: return "^";
        case Op::Shl: return "<<";
        case Op::LShr: return ">>";
        case Op::AShr: return ">>>";
        case Op::Eq: return "==";
        case Op::Ne: return "!=";
        case Op::Lt: return "<";
        case Op::Le: return "<=";
        case Op::Gt: return ">";
        case Op::Ge: return ">=";
        case Op::LogAnd: return "&&";
        case Op::LogOr: return "||";
        case Op::Ite: return "?:";
        case Op::Concat: return "concat";
        case Op::Extract: return "extract";
        case Op::ZExt: return "zext";
        case Op::SExt: return "sext";
        case Op::IntToReal: return "$itor";
        case Op::RealToIntRound: return "real2int";
        case Op::RealToIntTrunc: return "$rtoi";
    }
    return "?";
}

namespace {

/// Writes one expression, with names for shared subexpressions if it would become too long.
class ExprWriter {
public:
    ExprWriter(const TransitionSystem& ts, const ExprPtr& root) : ts_(ts) {
        if (treeSize(root) > IrPrinter::kMaxInlineNodes)
            findShared(root);
    }

    std::string write(const ExprPtr& root) {
        std::ostringstream os;
        printNode(os, root);
        // Printing a definition may give names to further nodes.
        for (size_t i = 0; i < named_.size(); ++i) {
            os << (i == 0 ? " where " : ", ") << '%' << i + 1 << " = ";
            const ExprPtr definition = named_[i]; // a copy: `named_` may grow meanwhile
            printNode(os, definition);
        }
        return os.str();
    }

private:
    /// Shared nodes with fewer nodes than this are repeated: a name would not be shorter.
    static constexpr size_t kMinNamedNodes = 8;

    /// Number of nodes of `e` written out in full, limited to avoid an overflow.
    size_t treeSize(const ExprPtr& e) {
        if (auto it = sizes_.find(e.get()); it != sizes_.end())
            return it->second;
        size_t size = 1;
        for (const auto& arg : e->args)
            size = std::min(size + treeSize(arg), std::numeric_limits<size_t>::max() / 2);
        sizes_.emplace(e.get(), size);
        return size;
    }

    void findShared(const ExprPtr& e) {
        if (!visited_.insert(e.get()).second) {
            if (treeSize(e) >= kMinNamedNodes)
                names_.emplace(e.get(), 0);
            return;
        }
        for (const auto& arg : e->args)
            findShared(arg);
    }

    void print(std::ostream& os, const ExprPtr& e) {
        const auto it = names_.find(e.get());
        if (it == names_.end()) {
            printNode(os, e);
            return;
        }
        if (it->second == 0) {
            named_.push_back(e);
            it->second = named_.size();
        }
        os << '%' << it->second;
    }

    void printNode(std::ostream& os, const ExprPtr& e);

    const TransitionSystem& ts_;
    std::unordered_map<const Expr*, size_t> sizes_;
    VisitedSet visited_;
    std::unordered_map<const Expr*, size_t> names_; ///< Number of a shared node, or 0 before use.
    std::vector<ExprPtr> named_;                    ///< Node `%i` at position `i - 1`.
};

void ExprWriter::printNode(std::ostream& os, const ExprPtr& e) {
    switch (e->op) {
        case Op::ConstBV: {
            const auto& b = e->bits();
            os << e->sort.width << "'b";
            for (size_t i = b.size(); i-- > 0;)
                os << (b[i] ? '1' : '0');
            return;
        }
        case Op::ConstReal: os << e->text(); return;
        case Op::Var: os << ts_.signals.at(e->var()).name; return;
        case Op::Extract:
            print(os, e->args[0]);
            os << '[' << e->hi() << ':' << e->lo() << ']';
            return;
        case Op::Ite:
            os << '(';
            print(os, e->args[0]);
            os << " ? ";
            print(os, e->args[1]);
            os << " : ";
            print(os, e->args[2]);
            os << ')';
            return;
        default: break;
    }

    if (e->args.size() == 2 && e->op != Op::Concat) {
        os << '(';
        print(os, e->args[0]);
        os << ' ' << IrPrinter::opName(e->op) << ' ';
        print(os, e->args[1]);
        os << ')';
        return;
    }

    os << IrPrinter::opName(e->op);
    if (e->op == Op::ZExt || e->op == Op::SExt || e->op == Op::RealToIntRound ||
        e->op == Op::RealToIntTrunc)
        os << '<' << e->sort.width << '>';
    os << '(';
    for (size_t i = 0; i < e->args.size(); ++i) {
        if (i)
            os << ", ";
        print(os, e->args[i]);
    }
    os << ')';
}

} // namespace

std::string IrPrinter::formatExpr(const ExprPtr& e) const { return ExprWriter(ts_, e).write(e); }

std::string IrPrinter::dump() const {
    std::ostringstream os;
    os << "transition system '" << ts_.top << "'\n";
    for (const auto& s : ts_.signals) {
        os << "  " << toString(s.kind) << ' ' << s.sort.str() << ' ' << s.name;
        if (s.kind == SignalKind::Wire && s.def)
            os << " = " << formatExpr(s.def);
        if (s.kind == SignalKind::State) {
            os << "\n      init = " << (s.init ? formatExpr(s.init) : std::string("<free>"));
            os << "\n      next = " << (s.next ? formatExpr(s.next) : std::string("<hold>"));
        }
        os << '\n';
    }
    for (const auto& p : ts_.properties) {
        os << "  " << toString(p.kind) << ' ' << p.name << ": ";
        if (p.enable && !(p.enable->constBool() && *p.enable->constBool()))
            os << "if " << formatExpr(p.enable) << " then ";
        os << formatExpr(p.cond) << "   // " << p.location << '\n';
    }
    for (const auto& w : ts_.warnings)
        os << "  warning: " << w << '\n';
    return os.str();
}

std::string toString(const TransitionSystem& ts, const ExprPtr& e) {
    return IrPrinter(ts).formatExpr(e);
}

std::string dump(const TransitionSystem& ts) {
    return IrPrinter(ts).dump();
}

} // namespace formalrnm::ir
