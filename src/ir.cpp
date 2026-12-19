// SPDX-License-Identifier: MIT
#include "formalrnm/ir.hpp"

#include <sstream>

namespace formalrnm::ir {

namespace {

const char* opName(Op op) {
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

void print(std::ostream& os, const TransitionSystem& ts, const ExprPtr& e) {
    switch (e->op) {
        case Op::ConstBV: {
            os << e->sort.width << "'b";
            for (size_t i = e->bits.size(); i-- > 0;)
                os << (e->bits[i] ? '1' : '0');
            return;
        }
        case Op::ConstReal: os << e->text; return;
        case Op::Var: os << ts.signals.at(e->var).name; return;
        case Op::Extract:
            print(os, ts, e->args[0]);
            os << '[' << e->hi << ':' << e->lo << ']';
            return;
        case Op::Ite:
            os << '(';
            print(os, ts, e->args[0]);
            os << " ? ";
            print(os, ts, e->args[1]);
            os << " : ";
            print(os, ts, e->args[2]);
            os << ')';
            return;
        default: break;
    }

    if (e->args.size() == 2 && e->op != Op::Concat) {
        os << '(';
        print(os, ts, e->args[0]);
        os << ' ' << opName(e->op) << ' ';
        print(os, ts, e->args[1]);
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
        print(os, ts, e->args[i]);
    }
    os << ')';
}

} // namespace

std::string toString(const TransitionSystem& ts, const ExprPtr& e) {
    std::ostringstream os;
    print(os, ts, e);
    return os.str();
}

std::string dump(const TransitionSystem& ts) {
    std::ostringstream os;
    os << "transition system '" << ts.top << "'\n";
    for (auto& s : ts.signals) {
        os << "  " << toString(s.kind) << ' ' << s.sort.str() << ' ' << s.name;
        if (s.kind == SignalKind::Wire && s.def)
            os << " = " << toString(ts, s.def);
        if (s.kind == SignalKind::State) {
            os << "\n      init = " << (s.init ? toString(ts, s.init) : std::string("<free>"));
            os << "\n      next = " << (s.next ? toString(ts, s.next) : std::string("<hold>"));
        }
        os << '\n';
    }
    for (auto& p : ts.properties) {
        os << "  " << (p.kind == Property::Kind::Assert ? "assert " : "assume ") << p.name << ": ";
        if (p.enable && !(p.enable->constBool() && *p.enable->constBool()))
            os << "if " << toString(ts, p.enable) << " then ";
        os << toString(ts, p.cond) << "   // " << p.location << '\n';
    }
    for (auto& w : ts.warnings)
        os << "  warning: " << w << '\n';
    return os.str();
}

} // namespace formalrnm::ir
