// SPDX-License-Identifier: MIT
// Selecting properties: a name can refer to several properties, and each must get its own
// verdict from every engine and export, whether or not names are unique.

#include "bmc.hpp"
#include "coi.hpp"
#include "ir.hpp"
#include "smt_exporter.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

using namespace formalrnm;
using namespace formalrnm::ir;

namespace {

ExprPtr lessThan(const ExprPtr& a, uint64_t limit) {
    return mkExpr(Op::Lt, Sort::boolean(), {a, mkBV(limit, 4)});
}

/// Counters that wrap at 2, 4, 8 and 16, each with an assertion `count < 8` of the given name:
/// the first three hold, the last fails at cycle 8.
TransitionSystem counters(const std::vector<std::string>& names) {
    TransitionSystem ts;
    ts.top = "counters";
    for (uint32_t i = 0; i < names.size(); ++i) {
        auto id = ts.addSignal({.name = "n" + std::to_string(i),
                                .sort = Sort::bv(4),
                                .kind = SignalKind::State});
        ts.signals[id].init = mkBV(0, 4);
        ts.signals[id].next =
            mkExpr(Op::BitAnd, Sort::bv(4),
                   {mkExpr(Op::Add, Sort::bv(4), {ts.ref(id), mkBV(1, 4)}),
                    mkBV((uint64_t{2} << i) - 1, 4)});
        ts.properties.push_back({.kind = Property::Kind::Assert,
                                 .name = names[i],
                                 .cond = lessThan(ts.ref(id), 8),
                                 .enable = mkTrue()});
    }
    return ts;
}

} // namespace

TEST_CASE("matchPropertyName tells full names, labels, and others apart", "[bmc][selection]") {
    CHECK(matchPropertyName("u0.g[1].p", "u0.g[1].p") == NameMatch::Exact);
    CHECK(matchPropertyName("u0.p#2", "u0.p") == NameMatch::Exact);
    CHECK(matchPropertyName("u0.p#2", "u0.p#2") == NameMatch::Exact);
    CHECK(matchPropertyName("u0.p#2", "u0.p#1") == NameMatch::None);
    CHECK(matchPropertyName("u0.g[1].p", "p") == NameMatch::Label);
    CHECK(matchPropertyName("u0.g[1].p", "g[1].p") == NameMatch::Label);
    CHECK(matchPropertyName("u0.p#2", "p") == NameMatch::Label);
    CHECK(matchPropertyName("u0.xp", "p") == NameMatch::None);
    CHECK(matchPropertyName("u0.p", "u0") == NameMatch::None);
    CHECK(matchPropertyName("u0.p", "") == NameMatch::None);
}

TEST_CASE("Properties with equal names keep separate verdicts in every engine",
          "[bmc][kinduction][spacer][coi][selection]") {
    const auto ts = counters({"p", "p", "p", "p"});
    for (Engine engine : {Engine::Bmc, Engine::KInduction, Engine::Spacer}) {
        for (bool coi : {true, false}) {
            for (uint32_t jobs : {1U, 4U}) {
                if (engine == Engine::Spacer && (!coi || jobs == 1))
                    continue; // slow, and selects properties the same way
                INFO("engine " << static_cast<int>(engine) << " coi " << coi << " jobs " << jobs);
                const auto report =
                    check(ts, {.depth = 10, .engine = engine, .enableCoi = coi, .jobs = jobs});
                REQUIRE(report.results.size() == 4);
                for (size_t i = 0; i < 3; ++i)
                    CHECK(report.results[i].passed());
                CHECK(report.results[3].status == CheckStatus::Fail);
                REQUIRE(report.results[3].cex.has_value());
                CHECK(report.results[3].cex->failCycle == 8);
                CHECK_FALSE(report.allPassed());
            }
        }
    }
}

TEST_CASE("A label selects the property in all instances", "[bmc][selection]") {
    const auto ts = counters({"u0.p", "u1.p", "u1.q", "u2.p"});
    const auto byLabel = check(ts, {.depth = 10, .property = "p"});
    REQUIRE(byLabel.results.size() == 3);
    CHECK_FALSE(byLabel.allPassed());

    const auto exact = check(ts, {.depth = 10, .property = "u1.p"});
    REQUIRE(exact.results.size() == 1);
    CHECK(exact.allPassed());

    CHECK_THROWS_AS(check(ts, {.depth = 10, .property = "u3.p"}), std::runtime_error);
    CHECK_THROWS_AS(ts.selectCheckables("nothing"), std::runtime_error);
}

TEST_CASE("COI for one property does not depend on others with its name", "[coi][selection]") {
    const auto ts = counters({"p", "p", "p", "p"});
    for (size_t i = 0; i < ts.properties.size(); ++i) {
        const auto coi = CoiPruner(ts).pruneTo({&ts.properties[i]});
        REQUIRE(coi.pruned.properties.size() == 1);
        REQUIRE(coi.pruned.signals.size() == 1);
        CHECK(coi.pruned.signals[0].name == "n" + std::to_string(i));
    }
}

TEST_CASE("Export writes the property it was asked for", "[smt][selection]") {
    const auto ts = counters({"p", "p", "p", "p"});
    for (size_t i = 0; i < ts.properties.size(); ++i) {
        const std::string text =
            exportSmt(ts, {.format = SmtFormat::Chc, .target = &ts.properties[i]});
        for (size_t k = 0; k < ts.properties.size(); ++k) {
            INFO("property " << i << " signal " << k);
            CHECK((text.find("n" + std::to_string(k)) != std::string::npos) == (i == k));
        }
    }
}
