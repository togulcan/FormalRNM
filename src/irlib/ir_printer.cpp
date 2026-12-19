// SPDX-License-Identifier: MIT
#include "ir_printer.hpp"

#include <sstream>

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

void IrPrinter::printExpr(std::ostream& os, const ExprPtr& e) const {
    switch (e->op) {
        case Op::ConstBV: {
            os << e->sort.width << "'b";
            for (size_t i = e->bits.size(); i-- > 0;)
                os << (e->bits[i] ? '1' : '0');
            return;
        }
        case Op::ConstReal: os << e->text; return;
        case Op::Var: os << ts_.signals.at(e->var).name; return;
        case Op::Extract:
            printExpr(os, e->args[0]);
            os << '[' << e->hi << ':' << e->lo << ']';
            return;
        case Op::Ite:
            os << '(';
            printExpr(os, e->args[0]);
            os << " ? ";
            printExpr(os, e->args[1]);
            os << " : ";
            printExpr(os, e->args[2]);
            os << ')';
            return;
        default: break;
    }

    if (e->args.size() == 2 && e->op != Op::Concat) {
        os << '(';
        printExpr(os, e->args[0]);
        os << ' ' << opName(e->op) << ' ';
        printExpr(os, e->args[1]);
        os << ')';
        return;
    }

    os << opName(e->op);
    if (e->op == Op::ZExt || e->op == Op::SExt || e->op == Op::RealToIntRound ||
        e->op == Op::RealToIntTrunc)
        os << '<' << e->sort.width << '>';
    os << '(';
    for (size_t i = 0; i < e->args.size(); ++i) {
        if (i)
            os << ", ";
        printExpr(os, e->args[i]);
    }
    os << ')';
}

std::string IrPrinter::formatExpr(const ExprPtr& e) const {
    std::ostringstream os;
    printExpr(os, e);
    return os.str();
}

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
        os << "  " << (p.kind == Property::Kind::Assert ? "assert " : "assume ") << p.name << ": ";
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
