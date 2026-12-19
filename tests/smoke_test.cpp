// Toolchain smoke test.
//
// Proves, independently of FormalRNM's own pipeline, that:
//   * slang parses + elaborates an SV-RNM design with -DFORMAL, `real`
//     ports/variables, $itor(), an immediate `assume`, and a concurrent
//     `assert property`;
//   * the Z3 C++ API solves a mixed BitVec + Real query.

#include <catch2/catch_test_macros.hpp>

#include <slang/ast/ASTVisitor.h>
#include <slang/ast/Compilation.h>
#include <slang/ast/expressions/CallExpression.h>
#include <slang/ast/statements/MiscStatements.h>
#include <slang/ast/symbols/CompilationUnitSymbols.h>
#include <slang/ast/symbols/InstanceSymbols.h>
#include <slang/ast/symbols/PortSymbols.h>
#include <slang/ast/types/Type.h>
#include <slang/driver/Driver.h>

#include <z3++.h>

#include <memory>
#include <string>
#include <vector>

namespace {

using namespace slang;

struct Features {
    int itorCalls = 0;
    int immediateAssumes = 0;
    int concurrentAsserts = 0;
    int realVariables = 0;
};

struct Elaborated {
    std::unique_ptr<driver::Driver> driver;
    std::unique_ptr<ast::Compilation> compilation;
    bool ok = false;
};

Elaborated elaborate(const std::string& file, bool defineFormal) {
    Elaborated e;
    e.driver = std::make_unique<driver::Driver>();
    auto& d = *e.driver;
    d.addStandardArgs();

    std::vector<const char*> argv{"smoke", file.c_str()};
    if (defineFormal)
        argv.push_back("-DFORMAL");

    REQUIRE(d.parseCommandLine(static_cast<int>(argv.size()), argv.data()));
    REQUIRE(d.processOptions());
    REQUIRE(d.parseAllSources());
    e.compilation = d.createCompilation();
    d.reportCompilation(*e.compilation, /*quiet=*/true);
    e.ok = d.diagEngine.getNumErrors() == 0;
    return e;
}

Features collect(ast::Compilation& comp) {
    Features f;
    auto visitor = ast::makeVisitor(
        [&](auto& v, const ast::CallExpression& call) {
            if (call.isSystemCall() && call.getSubroutineName() == "$itor")
                f.itorCalls++;
            v.visitDefault(call);
        },
        [&](auto& v, const ast::ImmediateAssertionStatement& s) {
            if (s.assertionKind == ast::AssertionKind::Assume)
                f.immediateAssumes++;
            v.visitDefault(s);
        },
        [&](auto& v, const ast::ConcurrentAssertionStatement& s) {
            if (s.assertionKind == ast::AssertionKind::Assert)
                f.concurrentAsserts++;
            v.visitDefault(s);
        },
        [&](auto& v, const ast::VariableSymbol& var) {
            if (var.getType().isFloating())
                f.realVariables++;
            v.visitDefault(var);
        });
    comp.getRoot().visit(visitor);
    return f;
}

} // namespace

TEST_CASE("slang elaborates an SV-RNM design with -DFORMAL", "[smoke][slang]") {
    auto e = elaborate(FORMALRNM_TEST_DATA_DIR "/smoke.sv", /*defineFormal=*/true);
    REQUIRE(e.ok);

    auto tops = e.compilation->getRoot().topInstances;
    REQUIRE(tops.size() == 1);
    CHECK(tops[0]->name == "smoke");

    // `real` input port.
    auto* vin = tops[0]->body.findPort("vin");
    REQUIRE(vin != nullptr);
    REQUIRE(vin->kind == ast::SymbolKind::Port);
    CHECK(vin->as<ast::PortSymbol>().getType().isFloating());

    auto f = collect(*e.compilation);
    CHECK(f.itorCalls == 1);
    CHECK(f.immediateAssumes == 1);
    CHECK(f.concurrentAsserts == 1);
    CHECK(f.realVariables >= 2); // vin/vout port-backing vars + `scaled`
}

TEST_CASE("formal-only code disappears without -DFORMAL", "[smoke][slang]") {
    auto e = elaborate(FORMALRNM_TEST_DATA_DIR "/smoke.sv", /*defineFormal=*/false);
    REQUIRE(e.ok);
    auto f = collect(*e.compilation);
    CHECK(f.immediateAssumes == 0);
    CHECK(f.concurrentAsserts == 0);
    CHECK(f.itorCalls == 1);
}

TEST_CASE("Z3 solves a mixed BitVec + Real query", "[smoke][z3]") {
    z3::context ctx;
    z3::solver s(ctx);

    z3::expr code = ctx.bv_const("code", 4); // 4-bit DAC code
    z3::expr vin = ctx.real_const("vin");    // analog input

    // vout = code * 0.1 + vin  (bv -> int -> real bridge, as $itor() does)
    z3::expr codeReal = z3::to_real(z3::bv2int(code, /*signed=*/false));
    z3::expr vout = codeReal * ctx.real_val("1/10") + vin;

    s.add(vin >= ctx.real_val(0) && vin <= ctx.real_val("9/5"));
    s.add(vout > ctx.real_val(3)); // needs code >= 13 given vin <= 1.8
    s.add(z3::ult(code, ctx.bv_val(14, 4)));

    REQUIRE(s.check() == z3::sat);
    z3::model m = s.get_model();
    CHECK(m.eval(code).get_numeral_uint() == 13);

    // And the strengthened query is UNSAT.
    s.add(vin < ctx.real_val("17/10"));
    CHECK(s.check() == z3::unsat);
}
