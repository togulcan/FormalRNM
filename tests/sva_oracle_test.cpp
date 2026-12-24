// SPDX-License-Identifier: MIT
//
// Random SVA properties against an evaluator that enumerates evaluation attempts directly on the
// waveform, as IEEE 1800 defines them (clause 16). It shares no code with the frontend, which
// lowers the same properties to monitor registers.

#include "bmc.hpp"
#include "convert.hpp"
#include "frontend.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

using namespace formalrnm;

namespace {

constexpr int kCycles = 16;
/// `$past` depth used at most. Properties are disabled before this cycle, so that the documented
/// "no check until history exists" rule does not matter here.
constexpr int kHistory = 3;

ir::TransitionSystem compile(const std::string& sv) {
    static int counter = 0;
    const auto path = std::filesystem::temp_directory_path() /
                      ("formalrnm_sva_oracle_" + std::to_string(std::random_device{}()) + "_" +
                       std::to_string(++counter) + ".sv");
    std::ofstream(path) << sv;
    struct Cleanup {
        std::filesystem::path p;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove(p, ec);
        }
    } cleanup{path};
    auto elab = elaborate({.files = {path.string()}});
    INFO(elab.diagnostics);
    REQUIRE(elab.ok());
    return convert(*elab.design);
}

using Wave = std::array<bool, kCycles>;

/// A condition with its value at each cycle.
struct Bool {
    std::string text;
    std::function<bool(int)> at;
};

/// `first ##[min:max] next ...`; the first element may be delayed as well.
struct Step {
    int min, max;
    Bool cond;
};
using Sequence = std::vector<Step>;

struct Expected {
    std::string name, text;
    std::optional<int> hit; ///< First failing cycle (assert) or first match (cover).
};

class Generator {
public:
    explicit Generator(uint32_t seed) : rng_(seed) {
        for (auto* w : {&a_, &b_, &c_}) {
            bool cur = pick(2);
            for (auto& v : *w) {
                v = cur;
                if (pick(100) < 45)
                    cur = !cur;
            }
        }
        for (int t = 0; t < kCycles; ++t)
            r_[t] = t < kHistory || pick(100) < 8;
    }

    std::string design(const std::vector<Expected>& props) const {
        std::ostringstream os;
        os << "module waves (input logic clk);\n";
        for (const auto& [name, w] : std::map<std::string, const Wave*>{
                 {"a", &a_}, {"b", &b_}, {"c", &c_}, {"r", &r_}}) {
            os << "  logic [" << kCycles - 1 << ":0] w_" << name << " = " << kCycles << "'b";
            for (int t = kCycles - 1; t >= 0; --t)
                os << (*w)[t];
            os << ";\n  always_ff @(posedge clk) w_" << name << " <= w_" << name << " >> 1;\n"
               << "  wire " << name << " = w_" << name << "[0];\n";
        }
        for (const auto& p : props)
            os << "  " << p.name << ": " << p.text << ";\n";
        os << "endmodule\n";
        return os.str();
    }

    Expected next(int index) {
        const std::string n = std::to_string(index);
        const std::string head = "(@(posedge clk) disable iff (r) ";
        switch (pick(7)) {
            case 0: {
                const Bool p = property(3);
                return {"p_bool" + n, "assert property " + head + p.text + ")",
                        firstFailure([&](int s) { return p.at(s) ? kNone : s; })};
            }
            case 1: {
                // Both operands start in the same cycle, so the left one must take no time (a
                // sequence is rejected, see rejection_messages.tcl).
                const Bool ant = condition();
                const Sequence cons = consequent();
                return {"p_implies" + n,
                        "assert property " + head + ant.text + " implies " + wrap(text(cons)) + ")",
                        firstFailure([&](int s) { return ant.at(s) ? failure(cons, s) : kNone; })};
            }
            case 2: {
                // Must hold from every cycle, so use conditions that are mostly true.
                Sequence seq = sequence(false);
                for (auto& step : seq) {
                    for (int i = 0; i < 4; ++i) {
                        const Bool x = step.cond, y = condition();
                        step.cond = {"(" + x.text + " || " + y.text + ")",
                                     [=](int t) { return x.at(t) || y.at(t); }};
                    }
                }
                return {"p_seq" + n, "assert property " + head + wrap(text(seq)) + ")",
                        firstFailure([&](int s) { return failure(seq, s); })};
            }
            case 3: {
                const Sequence seq = sequence(true);
                return {"c_seq" + n, "cover property " + head + text(seq) + ")", firstMatch(seq)};
            }
            default: {
                // Implications with every combination of antecedent and consequent.
                const Sequence ant = sequence(true);
                const bool overlapped = pick(2);
                const std::string op = overlapped ? " |-> " : " |=> ";
                const int offset = overlapped ? 0 : 1;
                if (pick(3) == 0) {
                    const Bool cons = property(2);
                    return {"p_impl" + n,
                            "assert property " + head + text(ant) + op + cons.text + ")",
                            firstFailure([&](int s) {
                                int first = kNone;
                                for (int e : matches(ant, s)) {
                                    if (e + offset < kCycles && !cons.at(e + offset))
                                        first = std::min(first, e + offset);
                                }
                                return first;
                            })};
                }
                const Sequence cons = consequent();
                return {"p_impl_seq" + n,
                        "assert property " + head + text(ant) + op + wrap(text(cons)) + ")",
                        firstFailure([&](int s) {
                            int first = kNone;
                            for (int e : matches(ant, s))
                                first = std::min(first, failure(cons, e + offset));
                            return first;
                        })};
            }
        }
    }

private:
    static constexpr int kNone = 1000;

    int pick(int n) { return static_cast<int>(rng_() % static_cast<unsigned>(n)); }

    Bool signal() {
        switch (pick(3)) {
            case 0: return {"a", [this](int t) { return a_[t]; }};
            case 1: return {"b", [this](int t) { return b_[t]; }};
            default: return {"c", [this](int t) { return c_[t]; }};
        }
    }

    Bool condition() {
        const Bool x = signal(), y = signal();
        const auto was = [x](int t) { return x.at(t - 1); };
        switch (pick(9)) {
            case 0: return {"$rose(" + x.text + ")", [=](int t) { return !was(t) && x.at(t); }};
            case 1: return {"$fell(" + x.text + ")", [=](int t) { return was(t) && !x.at(t); }};
            case 2: return {"$stable(" + x.text + ")", [=](int t) { return was(t) == x.at(t); }};
            case 3: return {"$changed(" + x.text + ")", [=](int t) { return was(t) != x.at(t); }};
            case 4: {
                const int n = 1 + pick(kHistory);
                return {"$past(" + x.text + ", " + std::to_string(n) + ")",
                        [=](int t) { return x.at(t - n); }};
            }
            case 5: return {"(" + x.text + " && !" + y.text + ")",
                            [=](int t) { return x.at(t) && !y.at(t); }};
            case 6: return {"(" + x.text + " || " + y.text + ")",
                            [=](int t) { return x.at(t) || y.at(t); }};
            default: return x;
        }
    }

    /// A property without delays: SVA connectives over conditions.
    Bool property(int depth) {
        if (depth == 0 || pick(4) == 0)
            return condition();
        const Bool x = property(depth - 1);
        if (pick(5) == 0)
            return {"(not " + x.text + ")", [=](int t) { return !x.at(t); }};
        const Bool y = property(depth - 1);
        const auto binary = [&](const char* op, std::function<bool(bool, bool)> f) -> Bool {
            return {"(" + x.text + " " + op + " " + y.text + ")",
                    [=](int t) { return f(x.at(t), y.at(t)); }};
        };
        switch (pick(5)) {
            case 0: return binary("and", [](bool l, bool r) { return l && r; });
            case 1: return binary("or", [](bool l, bool r) { return l || r; });
            case 2: return binary("iff", [](bool l, bool r) { return l == r; });
            case 3: return binary("implies", [](bool l, bool r) { return !l || r; });
            default: {
                const Bool ant = condition();
                return {"(" + ant.text + " |-> " + y.text + ")",
                        [=](int t) { return !ant.at(t) || y.at(t); }};
            }
        }
    }

    /// One to three steps with fixed delays, or also ranged ones.
    Sequence sequence(bool ranges) {
        Sequence seq{{0, 0, condition()}};
        if (pick(8) == 0)
            seq[0].min = seq[0].max = 1 + pick(2);
        for (int n = pick(3); n > 0; --n) {
            const int min = pick(3);
            seq.push_back({min, ranges ? min + pick(3) : min, condition()});
        }
        return seq;
    }

    /// Supported consequents: fixed delays, or a single ranged delay.
    Sequence consequent() {
        if (pick(2))
            return sequence(false);
        const int min = pick(3);
        return {{min, min + pick(3), condition()}};
    }

    static std::string text(const Sequence& seq) {
        std::string out;
        for (size_t i = 0; i < seq.size(); ++i) {
            const auto& s = seq[i];
            if (s.min != s.max)
                out += "##[" + std::to_string(s.min) + ":" + std::to_string(s.max) + "] ";
            else if (i > 0 || s.max > 0)
                out += "##" + std::to_string(s.min) + " ";
            out += s.cond.text + (i + 1 < seq.size() ? " " : "");
        }
        return out;
    }

    /// `strong` and `weak` differ only for attempts that never finish.
    std::string wrap(const std::string& seq) {
        switch (pick(5)) {
            case 0: return "strong(" + seq + ")";
            case 1: return "weak(" + seq + ")";
            case 2: return "(" + seq + ")";
            default: return seq;
        }
    }

    /// End cycles of all matches of `seq` that start at cycle `s`, in ascending order.
    std::vector<int> matches(const Sequence& seq, int s) const {
        std::vector<int> ends{s};
        for (const auto& step : seq) {
            std::vector<int> next;
            for (int e : ends) {
                for (int d = step.min; d <= step.max; ++d) {
                    if (e + d < kCycles && step.cond.at(e + d))
                        next.push_back(e + d);
                }
            }
            std::sort(next.begin(), next.end());
            next.erase(std::unique(next.begin(), next.end()), next.end());
            ends = std::move(next);
        }
        return ends;
    }

    /// Cycle at which it is certain that `seq` started at `s` cannot match, or `kNone`.
    int failure(const Sequence& seq, int s) const {
        int t = s;
        for (const auto& step : seq) {
            // Only the last step may have a range (see `consequent`).
            bool ok = false;
            for (int d = step.min; d <= step.max; ++d) {
                if (t + d >= kCycles)
                    return kNone;
                ok = ok || step.cond.at(t + d);
            }
            t += step.max;
            if (!ok)
                return t;
        }
        return kNone;
    }

    bool live(int from, int to) const {
        return std::none_of(r_.begin() + from, r_.begin() + to + 1, [](bool r) { return r; });
    }

    /// `fail(s)` is the cycle at which the attempt started at `s` fails.
    std::optional<int> firstFailure(const std::function<int(int)>& fail) const {
        int first = kNone;
        for (int s = kHistory; s < kCycles; ++s) {
            const int f = fail(s);
            if (f < kCycles && live(s, f))
                first = std::min(first, f);
        }
        return first == kNone ? std::nullopt : std::optional(first);
    }

    std::optional<int> firstMatch(const Sequence& seq) const {
        int first = kNone;
        for (int s = kHistory; s < kCycles; ++s) {
            for (int e : matches(seq, s)) {
                if (live(s, e))
                    first = std::min(first, e);
            }
        }
        return first == kNone ? std::nullopt : std::optional(first);
    }

    std::mt19937 rng_;
    Wave a_{}, b_{}, c_{}, r_{};
};

} // namespace

TEST_CASE("Random SVA properties agree with the attempts on the waveform", "[sva][oracle]") {
    std::map<std::string, std::pair<int, int>> seen; // kind -> {hits, misses}
    for (uint32_t seed = 1; seed <= 40; ++seed) {
        Generator gen(seed);
        std::vector<Expected> props;
        for (int i = 0; i < 12; ++i)
            props.push_back(gen.next(i));
        const std::string sv = gen.design(props);
        INFO("seed " << seed << "\n" << sv);
        const auto rep = check(compile(sv), {.depth = kCycles,
                                             .enableCoi = seed % 2 == 0,
                                             .checkVacuity = false,
                                             .jobs = 1});
        REQUIRE(rep.results.size() == props.size());
        for (size_t i = 0; i < props.size(); ++i) {
            const auto& want = props[i];
            const auto& got = rep.results[i];
            REQUIRE(got.name == want.name);
            INFO(want.name << ": " << want.text);
            const auto hit = got.isCover() ? CheckStatus::Covered : CheckStatus::Fail;
            const auto miss = got.isCover() ? CheckStatus::Unreachable : CheckStatus::Pass;
            CHECK(std::string(toString(got.status)) == toString(want.hit ? hit : miss));
            if (want.hit && got.cex)
                CHECK(got.cex->failCycle == static_cast<uint32_t>(*want.hit));
            auto& count = seen[want.name.substr(0, want.name.find_first_of("0123456789"))];
            ++(want.hit ? count.first : count.second);
        }
    }
    // Every kind of property must have been seen with both outcomes.
    CHECK(seen.size() == 6);
    for (const auto& [kind, count] : seen) {
        std::cout << "[SVA ORACLE] " << kind << " hits=" << count.first
                  << " misses=" << count.second << '\n';
        CHECK(count.first >= 5);
        CHECK(count.second >= 5);
    }
}
