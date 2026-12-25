# SPDX-License-Identifier: MIT
"""Unit tests for FormalRNM Python (nanobind) bindings."""

import math
import os
from pathlib import Path
import tempfile
import unittest

import formalrnm as fr

REPO_ROOT = Path(__file__).resolve().parent.parent.parent.parent
EXAMPLES_DIR = Path(os.environ.get("FORMALRNM_EXAMPLES_DIR", REPO_ROOT / "examples"))


class TestFormalRnmPythonBindings(unittest.TestCase):
    def test_module_metadata(self):
        self.assertTrue(isinstance(fr.__version__, str))
        self.assertTrue(len(fr.__version__) > 0)

    def test_session_staged_read_and_elaborate(self):
        s = fr.Session()
        self.assertEqual(s.state, fr.SessionState.EMPTY)
        self.assertIsNone(s.top_module)

        # Fluent chaining
        ret = s.read(str(EXAMPLES_DIR / "uvlo_monitor.sv")).set_top("uvlo_monitor")
        self.assertIs(ret, s)

        ok = s.elaborate()
        self.assertTrue(ok, msg=s.diagnostics)
        self.assertEqual(s.state, fr.SessionState.ELABORATED)
        self.assertEqual(s.top_module, "uvlo_monitor")

        # BMC option changes keep cached elaboration intact
        s.set_depth(25).select_property("p_reset_when_low").set_show_monitors(True)
        self.assertEqual(s.state, fr.SessionState.ELABORATED)
        self.assertEqual(s.depth, 25)
        self.assertEqual(s.selected_property, "p_reset_when_low")
        self.assertTrue(s.show_monitors)

        s.clear_property_selection()
        self.assertIsNone(s.selected_property)

        # Frontend mutation invalidates elaboration
        s.set_param("V_OFFSET", 0.03)
        self.assertEqual(s.state, fr.SessionState.EMPTY)
        self.assertEqual(s.params, {"V_OFFSET": "0.03"})
        self.assertTrue(s.elaborate(), msg=s.diagnostics)

        s.add_define("EXTRA=1")
        self.assertEqual(s.state, fr.SessionState.EMPTY)
        self.assertIsNone(s.top_module)
        self.assertEqual(s.defines, ["EXTRA=1"])

        # Re-elaborate cleanly
        self.assertTrue(s.elaborate())
        self.assertEqual(s.top_module, "uvlo_monitor")

        s.reset()
        self.assertEqual(s.state, fr.SessionState.EMPTY)
        self.assertEqual(s.files, [])

    def test_report_lookup_with_instances(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "two.sv"
            path.write_text("""
                module lim (input logic clk, input real v);
                  c_lim: assert property (@(posedge clk) v <= 1.0);
                endmodule
                module top (input logic clk, input real va);
                  lim u0 (.clk, .v(va > 1.0 ? 1.0 : va));
                  lim u1 (.clk, .v(va));
                  p_top: assert property (@(posedge clk) 1'b1);
                endmodule
            """)
            s = fr.Session().read(str(path))
            self.assertTrue(s.elaborate(), msg=s.diagnostics)
            report = s.set_depth(3).prove()
        self.assertEqual([r.name for r in report.results], ["u0.c_lim", "u1.c_lim", "p_top"])
        self.assertTrue(report["u0.c_lim"].passed)
        self.assertFalse(report["u1.c_lim"].passed)
        self.assertEqual(report["p_top"].name, "p_top")
        self.assertIn("c_lim", report)
        self.assertNotIn("lim", report)
        with self.assertRaisesRegex(KeyError, "ambiguous"):
            report["c_lim"]  # one instance passes, the other fails
        with self.assertRaisesRegex(KeyError, "not found"):
            report["u2.c_lim"]

    def test_session_elaborate_failure(self):
        s = fr.Session()
        s.read("/nonexistent/does_not_exist.sv")
        self.assertFalse(s.elaborate())
        self.assertEqual(s.state, fr.SessionState.EMPTY)
        self.assertTrue(len(s.diagnostics) > 0)

    def test_load_job_and_parse_toml(self):
        job = fr.load_job(str(EXAMPLES_DIR / "uvlo_monitor.toml"))
        self.assertEqual(job.top, "uvlo_monitor")
        self.assertEqual(job.depth, 10)
        self.assertEqual(len(job.files), 1)

        s = fr.Session()
        s.apply_job(job)
        self.assertTrue(s.elaborate(), msg=s.diagnostics)
        self.assertEqual(s.top_module, "uvlo_monitor")

        parsed = fr.parse_job_toml(
            """
            [design]
            files = ["dut.sv"]
            top = "dut"
            defines = ["W=8"]

            [bmc]
            depth = 12
            property = "p_ok"
            """,
            base_dir="/proj",
        )
        self.assertEqual(parsed.files, ["/proj/dut.sv"])
        self.assertEqual(parsed.top, "dut")
        self.assertEqual(parsed.defines, ["W=8"])
        self.assertEqual(parsed.depth, 12)
        self.assertEqual(parsed.property, "p_ok")

        with self.assertRaises(RuntimeError):
            fr.parse_job_toml("[design]\nfiles = []\n")

    def test_parse_sv_value(self):
        self.assertEqual(fr.parse_sv_value("1'b0"), 0)
        self.assertEqual(fr.parse_sv_value("1'b1"), 1)
        self.assertEqual(fr.parse_sv_value("4'b1010"), 10)
        self.assertEqual(fr.parse_sv_value("8'hff"), 255)
        self.assertEqual(fr.parse_sv_value("8'd42"), 42)
        self.assertAlmostEqual(fr.parse_sv_value("2.42"), 2.42)
        self.assertAlmostEqual(fr.parse_sv_value("-0.05"), -0.05)
        self.assertAlmostEqual(fr.parse_sv_value("121/50"), 2.42)
        self.assertEqual(fr.parse_sv_value(str(fr.TraceValue.real("-1/3", -1 / 3))), -1 / 3)
        root = fr.TraceValue.real("(root-obj (+ (^ x 2) (- 2)) 1)", -math.sqrt(2))
        self.assertAlmostEqual(fr.parse_sv_value(str(root)), -math.sqrt(2), places=5)
        self.assertEqual(fr.parse_sv_value("~x (irrational) y"), "~x (irrational) y")
        self.assertEqual(fr.parse_sv_value("x"), "x")

    def test_cex_to_waveforms(self):
        cex = fr.Counterexample(
            fail_cycle=2,
            cycles=[
                fr.TraceCycle(
                    0,
                    [
                        fr.TraceValue.real("2.50", 2.50),
                        fr.TraceValue.bv("0"),
                        fr.TraceValue.bv("1"),
                    ],
                ),
                fr.TraceCycle(
                    1,
                    [
                        fr.TraceValue.real("2.465", 2.465),
                        fr.TraceValue.bv("1"),
                        fr.TraceValue.bv("1"),
                    ],
                ),
                fr.TraceCycle(
                    2,
                    [
                        fr.TraceValue.real("493/200", 2.465),
                        fr.TraceValue.bv("1"),
                        fr.TraceValue.bv("0"),
                    ],
                ),
            ],
        )
        self.assertEqual(len(cex), 3)
        wf = fr.cex_to_waveforms(["vdd", "comp_low", "uvlo_rst_n"], cex)
        self.assertEqual(wf["cycle"], [0, 1, 2])
        self.assertEqual(wf["comp_low"], [0, 1, 1])
        self.assertEqual(wf["uvlo_rst_n"], [1, 1, 0])
        self.assertAlmostEqual(wf["vdd"][0], 2.50)
        self.assertAlmostEqual(wf["vdd"][1], 2.465)
        self.assertAlmostEqual(wf["vdd"][2], 2.465)

        raw_wf = fr.cex_to_waveforms(
            ["vdd", "comp_low", "uvlo_rst_n"], cex, parse_numbers=False
        )
        self.assertEqual(raw_wf["vdd"][2], "2.465")
        self.assertEqual(raw_wf["comp_low"][1], "1'b1")

    def test_session_prove_and_waveforms_e2e(self):
        s = fr.Session()
        s.apply_job(fr.load_job(str(EXAMPLES_DIR / "uvlo_monitor.toml")))
        self.assertTrue(s.elaborate(), msg=s.diagnostics)

        report = s.prove()
        self.assertEqual(s.state, fr.SessionState.PROVED)
        self.assertFalse(report.all_passed)
        self.assertEqual(report["p_reset_when_low"].status, fr.CheckStatus.PASS)
        self.assertEqual(report["p_hysteresis_holds"].status, fr.CheckStatus.PASS)

        fail_res = report["p_no_glitch_reset"]
        self.assertEqual(fail_res.status, fr.CheckStatus.FAIL)
        self.assertIsNotNone(fail_res.cex)
        self.assertGreaterEqual(fail_res.cex.fail_cycle, 4)

        wf = fr.cex_to_waveforms(s.signal_names(), fail_res.cex)
        self.assertIn("vdd", wf)
        self.assertIn("uvlo_rst_n", wf)
        self.assertEqual(wf["uvlo_rst_n"][-1], 0)
        self.assertGreaterEqual(wf["vdd"][-1], 2.46)

    def test_replay_in_floating_point(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "rounding.sv")
            with open(path, "w", encoding="utf-8") as f:
                f.write("module rounding(input real a);\n"
                        "  always_comb begin\n"
                        "    p_exact: assert (!(a == 3.0 && a * 0.1 == 0.3));\n"
                        "    p_both: assert (a < 2.0);\n"
                        "  end\n"
                        "endmodule\n")
            report = fr.Session().read(path).prove()
        self.assertEqual(report["p_exact"].status, fr.CheckStatus.FAIL)
        self.assertEqual(report["p_exact"].cex.float_replay, fr.FloatReplay.NOT_REPRODUCED)
        self.assertEqual(report["p_both"].cex.float_replay, fr.FloatReplay.REPRODUCED)
        self.assertEqual([w.split(":")[0] for w in report.warnings], ["p_exact"])

    def test_irrational_trace_values(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "root.sv")
            with open(path, "w") as f:
                f.write("module root(input real x, input logic [3:0] n, output real y);\n"
                        "  always_comb y = 2.0 * x;\n"
                        "  always_comb assume (x > 0.0);\n"
                        "  always_comb p: assert (x * x != 2.0);\n"
                        "endmodule\n")
            session = fr.Session().read(path)
            report = session.prove()
        cex = report["p"].cex
        self.assertEqual(cex.warning, "")
        self.assertFalse(cex.has_unknown_signals)
        x, n, y = cex.cycles[0].values
        self.assertTrue(x.is_irrational and x.is_real and not x.is_unknown)
        self.assertTrue(y.is_irrational)
        self.assertFalse(n.is_irrational)
        self.assertEqual(x.approx, math.sqrt(2))
        self.assertEqual(y.approx, math.sqrt(8))
        self.assertEqual(str(x), "~1.41421 (irrational)")
        self.assertTrue(x.rational.startswith("(root-obj"))
        self.assertFalse(fr.TraceValue.real("3/2", 1.5).is_irrational)
        self.assertFalse(fr.TraceValue.unknown_real().is_irrational)
        waves = fr.cex_to_waveforms(["x", "n", "y"], cex)
        self.assertEqual(waves["x"], [math.sqrt(2)])
        self.assertEqual(waves["y"], [math.sqrt(8)])

    def test_session_kinduction_unbounded_proof(self):
        s = fr.Session()
        s.read(str(EXAMPLES_DIR / "ldo_regulator.sv")).set_top("ldo_regulator")
        s.set_reset("rst_n", active_low=True)
        self.assertEqual(s.reset_signal, "rst_n")
        self.assertTrue(s.reset_active_low)
        self.assertTrue(s.elaborate(), msg=s.diagnostics)

        s.set_engine(fr.Engine.KINDUCTION).set_depth(5).select_property("p_vout_bounded_high")
        self.assertEqual(s.engine, fr.Engine.KINDUCTION)
        self.assertTrue(s.enable_coi)

        report = s.prove()
        self.assertTrue(report.all_proven)
        res = report["p_vout_bounded_high"]
        self.assertEqual(res.status, fr.CheckStatus.PROVEN)
        self.assertTrue(res.proven)
        self.assertEqual(res.induction_k, 1)

        # Disabling COI and proving a failing property under k-induction still catches CEX
        s.set_coi(False).select_property("p_always_pgood_when_en")
        self.assertFalse(s.enable_coi)
        fail_rep = s.prove()
        self.assertFalse(fail_rep.all_passed)
        self.assertFalse(fail_rep.all_proven)
        self.assertEqual(fail_rep["p_always_pgood_when_en"].status, fr.CheckStatus.FAIL)
        self.assertIsNotNone(fail_rep["p_always_pgood_when_en"].cex)

    def test_session_vacuity_and_cover_api(self):
        s = fr.Session()
        s.read(str(EXAMPLES_DIR / "uvlo_monitor.sv")).set_top("uvlo_monitor").set_depth(8)
        self.assertTrue(s.check_vacuity_enabled)
        self.assertFalse(s.strict_vacuity)
        s.set_vacuity(True).set_strict_vacuity(False)

        self.assertIsNone(s.check_assumptions())
        vac = s.check_vacuity()
        self.assertTrue(vac.assumptions_consistent)
        self.assertIsNone(vac.assume_conflict_cycle)
        self.assertTrue(vac.ok)

        self.assertTrue(hasattr(fr.CheckStatus, "COVERED"))
        self.assertTrue(hasattr(fr.CheckStatus, "UNREACHABLE"))
        self.assertTrue(hasattr(fr.PropertyKind, "COVER"))

    def test_session_cover_and_vacuity_e2e(self):
        designs_dir = REPO_ROOT / "tests" / "regression" / "designs"

        s = fr.Session()
        s.read(str(designs_dir / "uvlo_cover_vacuity.sv")).set_top("uvlo_cover_vacuity").set_depth(6)
        s.set_reset("rst_n", active_low=True)
        self.assertTrue(s.elaborate(), msg=s.diagnostics)

        # Cover witness
        s.select_property("c_uvlo_trips")
        cov_rep = s.prove()
        cov = cov_rep["c_uvlo_trips"]
        self.assertEqual(cov.status, fr.CheckStatus.COVERED)
        self.assertEqual(cov.kind, fr.PropertyKind.COVER)
        self.assertTrue(cov.is_cover)
        self.assertTrue(cov.covered)
        self.assertTrue(cov.passed)
        self.assertIsNotNone(cov.cex)
        wf = fr.cex_to_waveforms(s.signal_names(), cov.cex)
        self.assertEqual(wf["uvlo_trip"][-1], 1)

        # Unreachable cover
        s.select_property("c_cnt_reaches_3")
        unr_rep = s.prove()
        self.assertFalse(unr_rep.all_passed)
        self.assertEqual(unr_rep["c_cnt_reaches_3"].status, fr.CheckStatus.UNREACHABLE)

        # Vacuous assertion (warning vs strict failure)
        s.select_property("p_vacuous_negative_vdd").set_strict_vacuity(False)
        vac_rep = s.prove()
        self.assertTrue(vac_rep.all_passed)
        self.assertTrue(vac_rep.has_vacuous_properties)
        self.assertTrue(vac_rep["p_vacuous_negative_vdd"].vacuous)

        s.set_strict_vacuity(True)
        strict_rep = s.prove()
        self.assertFalse(strict_rep.all_passed)

        # Contradictory assumptions
        s.reset()
        s.read(str(designs_dir / "contradictory_assumes.sv")).set_top("contradictory_assumes").set_depth(5)
        self.assertTrue(s.elaborate(), msg=s.diagnostics)
        self.assertEqual(s.check_assumptions(), 0)
        bad_vac = s.check_vacuity()
        self.assertFalse(bad_vac.assumptions_consistent)
        self.assertEqual(bad_vac.assume_conflict_cycle, 0)
        self.assertFalse(bad_vac.ok)

    def test_explicit_reset_and_unknown_trace_value(self):
        job = fr.load_job(str(EXAMPLES_DIR / "uvlo_monitor.toml"))
        self.assertIsNone(job.reset_signal)
        self.assertTrue(job.auto_async_reset)

        s = fr.Session()
        s.read(str(EXAMPLES_DIR / "ldo_regulator.sv")).set_top("ldo_regulator")
        self.assertTrue(s.elaborate(), msg=s.diagnostics)

        # Structural async reset is auto-inferred by default -> vout proves unboundedly.
        s.set_engine(fr.Engine.KINDUCTION).set_depth(5).select_property("p_vout_bounded_high")
        rep_auto = s.prove()
        self.assertEqual(rep_auto["p_vout_bounded_high"].status, fr.CheckStatus.PROVEN)

        # disable_reset() turns off async-reset auto-inference -> vout fails at cycle 0.
        s.disable_reset().set_engine(fr.Engine.BMC).set_depth(3)
        self.assertFalse(s.auto_async_reset)
        rep_no_rst = s.prove()
        self.assertEqual(rep_no_rst["p_vout_bounded_high"].status, fr.CheckStatus.FAIL)
        self.assertEqual(rep_no_rst["p_vout_bounded_high"].cex.fail_cycle, 0)

        # clear_reset() restores structural auto-inference.
        s.clear_reset().set_engine(fr.Engine.KINDUCTION).set_depth(5)
        self.assertTrue(s.auto_async_reset)
        self.assertEqual(s.prove()["p_vout_bounded_high"].status, fr.CheckStatus.PROVEN)

        # Unknown TraceValue markers
        ub = fr.TraceValue.unknown_bv(4)
        ur = fr.TraceValue.unknown_real()
        self.assertTrue(ub.is_unknown)
        self.assertTrue(ur.is_unknown)
        self.assertEqual(str(ub), "?")
        self.assertEqual(str(ur), "?")
        self.assertIsNone(ub.as_uint())

    def test_wave2_options_limits_parallel_and_check_report(self):
        self.assertTrue(hasattr(fr, "CheckReport"))
        opt_names = fr.Session.option_names()
        for expected in (
            "depth",
            "engine",
            "timeout_ms",
            "rlimit",
            "jobs",
            "simple_path",
            "max_loop_iterations",
            "max_inline_depth",
            "multiclock",
        ):
            self.assertIn(expected, opt_names)

        job = fr.parse_job_toml(
            """
            [design]
            files = ["uvlo_monitor.sv"]
            top = "uvlo_monitor"
            reset = "rst_n"
            max_loop_iterations = 512
            max_inline_depth = 24
            [check]
            depth = 6
            engine = "bmc"
            simple_path = false
            timeout_ms = 2000
            rlimit = 0
            jobs = 2
            """,
            str(EXAMPLES_DIR),
        )
        self.assertEqual(job.max_loop_iterations, 512)
        self.assertEqual(job.max_inline_depth, 24)
        self.assertEqual(job.timeout_ms, 2000)
        self.assertEqual(job.jobs, 2)
        self.assertFalse(job.simple_path)

        s = fr.Session()
        s.apply_job(job)
        self.assertEqual(s.get_option("jobs"), "2")
        self.assertFalse(s.multiclock)
        self.assertTrue(s.set_multiclock(True).multiclock)
        s.set_multiclock(False)
        s.set_option("jobs", 4).set_simple_path(True).set_timeout(0).set_rlimit(1)
        self.assertEqual(s.jobs, 4)
        self.assertTrue(s.simple_path)
        self.assertEqual(s.rlimit, 1)

        s.select_property("p_no_glitch_reset")
        rep = s.prove()
        self.assertIsInstance(rep, fr.CheckReport)
        self.assertTrue(rep.has_unknown)
        self.assertFalse(rep.all_passed)
        self.assertEqual(rep["p_no_glitch_reset"].status, fr.CheckStatus.UNKNOWN)

    def test_reset_corner_cases_and_parallel_stress(self):
        designs_dir = REPO_ROOT / "tests" / "regression" / "designs"
        sv = str(designs_dir / "reset_corner_cases_stress.sv")

        s = fr.Session().read(sv).set_top("reset_corner_cases_stress")
        self.assertTrue(s.elaborate(), msg=s.diagnostics)

        # 1. Default auto-async reset: parallel jobs=4 matches serial jobs=1 across all 13 props.
        rep1 = s.set_engine(fr.Engine.KINDUCTION).set_depth(6).set_jobs(1).prove()
        rep4 = s.set_jobs(4).prove()
        self.assertEqual(len(rep1), 13)
        self.assertEqual(len(rep4), 13)
        for r1, r4 in zip(rep1.results, rep4.results):
            self.assertEqual(r1.name, r4.name)
            self.assertEqual(r1.status, r4.status)

        self.assertEqual(rep4["p_hier_cnt_bound"].status, fr.CheckStatus.PROVEN)
        self.assertEqual(rep4["p_arst_cnt_bound"].status, fr.CheckStatus.PROVEN)
        self.assertEqual(rep4["p_struct_rail_bound"].status, fr.CheckStatus.PROVEN)
        self.assertEqual(rep4["p_array_lanes_bound"].status, fr.CheckStatus.PROVEN)
        self.assertEqual(rep4["p_initial_blk_bound"].status, fr.CheckStatus.PROVEN)
        self.assertEqual(rep4["p_var_init_bound"].status, fr.CheckStatus.PROVEN)
        self.assertEqual(rep4["p_first_not_reset_fail"].status, fr.CheckStatus.FAIL)
        self.assertEqual(rep4["p_burst_not_reset_fail"].status, fr.CheckStatus.FAIL)
        self.assertEqual(rep4["p_worst_not_reset_fail"].status, fr.CheckStatus.FAIL)
        self.assertEqual(rep4["p_forgot_rst_fail"].status, fr.CheckStatus.FAIL)
        self.assertEqual(rep4["p_sync_rst_eq_11"].status, fr.CheckStatus.FAIL)

        # 2. disable_reset(): async resets become unconstrained, initial/var-init still prove.
        rep_off = s.disable_reset().set_depth(6).prove()
        self.assertEqual(rep_off["p_hier_cnt_bound"].status, fr.CheckStatus.FAIL)
        self.assertEqual(rep_off["p_arst_cnt_bound"].status, fr.CheckStatus.FAIL)
        self.assertEqual(rep_off["p_initial_blk_bound"].status, fr.CheckStatus.PROVEN)
        self.assertEqual(rep_off["p_var_init_bound"].status, fr.CheckStatus.PROVEN)

        # 3. Explicit sync reset override: ONLY sync_rst initializes; por_b/arst stay free.
        rep_sync = s.set_reset("sync_rst", active_low=False).set_depth(6).prove()
        self.assertEqual(rep_sync["p_sync_rst_eq_11"].status, fr.CheckStatus.PROVEN)
        self.assertEqual(rep_sync["p_hier_cnt_bound"].status, fr.CheckStatus.FAIL)
        self.assertEqual(rep_sync["p_arst_cnt_bound"].status, fr.CheckStatus.FAIL)

        # 4. clear_reset() restores default structural async-reset auto-inference.
        rep_restored = s.clear_reset().set_depth(6).prove()
        self.assertEqual(rep_restored["p_hier_cnt_bound"].status, fr.CheckStatus.PROVEN)
        self.assertEqual(rep_restored["p_arst_cnt_bound"].status, fr.CheckStatus.PROVEN)

    def test_smt_vmt_chc_export(self):
        sv = str(EXAMPLES_DIR / "uvlo_monitor.sv")
        s = fr.Session().read(sv).set_top("uvlo_monitor").set_depth(4)

        smt2 = s.export_smt(fr.SmtFormat.SMT2, property="p_no_glitch_reset")
        self.assertIn("(set-logic ", smt2)
        self.assertIn("(check-sat)", smt2)

        vmt = s.export_smt(fr.SmtFormat.VMT, property="p_no_glitch_reset")
        self.assertIn(":init true", vmt)
        self.assertIn(":trans true", vmt)
        self.assertIn(":invar-property 0", vmt)

        chc = s.export_smt(fr.SmtFormat.CHC, property="p_no_glitch_reset")
        self.assertIn("(set-logic HORN)", chc)
        self.assertIn("(declare-fun Inv ", chc)

        with tempfile.TemporaryDirectory() as tmp:
            out_path = os.path.join(tmp, "uvlo.vmt")
            s.write_smt(out_path, fr.SmtFormat.VMT, property="p_no_glitch_reset")
            with open(out_path, "r", encoding="utf-8") as f:
                self.assertEqual(f.read(), vmt)


if __name__ == "__main__":
    unittest.main()
