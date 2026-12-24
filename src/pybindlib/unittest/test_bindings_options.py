# SPDX-License-Identifier: MIT
"""Job settings, session settings and result objects as seen from Python."""

import os
import tempfile
import unittest
from pathlib import Path

import formalrnm as fr

DESIGN = """
module m #(parameter V = 0.5, parameter int W = 3) (
    input logic clk, rst, input logic [3:0] a, output logic [3:0] n);
  always_ff @(posedge clk or posedge rst) if (rst) n <= 4'd1; else n <= n + 4'd1;
  p_ok:   assert property (@(posedge clk) V > 0.0);
  p_bad:  assert property (@(posedge clk) disable iff (rst) n != 4'd3);
  p_past: assert property (@(posedge clk) $past(rst) |-> n == 4'd1);
  c_hit:  cover property (@(posedge clk) n == 4'd2);
`ifdef EXTRA
  p_extra: assert property (@(posedge clk) W == 7);
`endif
endmodule
"""

# JobConfig attribute -> a value that is not the default
JOB_SETTINGS = {
    "depth": 6,
    "engine": fr.Engine.KINDUCTION,
    "enable_coi": False,
    "check_vacuity": False,
    "strict_vacuity": True,
    "simple_path": False,
    "timeout_ms": 1234,
    "rlimit": 99999999,
    "jobs": 2,
    "show_monitors": True,
    "multiclock": True,
    "max_loop_iterations": 77,
    "max_inline_depth": 5,
    "auto_async_reset": False,
}


class BindingOptions(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.path = str(Path(self.tmp.name) / "m.sv")
        Path(self.path).write_text(DESIGN)

    def job(self):
        job = fr.JobConfig()
        job.files = [self.path]
        job.depth = 4
        return job

    def proven(self, **settings):
        job = self.job()
        for name, value in settings.items():
            setattr(job, name, value)
        session = fr.Session().apply_job(job)
        self.assertTrue(session.elaborate(), session.diagnostics)
        return session, session.prove()

    def test_job_settings_round_trip_and_reach_the_session(self):
        for name, value in JOB_SETTINGS.items():
            with self.subTest(setting=name):
                job = self.job()
                before = getattr(job, name)
                self.assertNotEqual(before, value)
                setattr(job, name, value)
                self.assertEqual(getattr(job, name), value)
                session = fr.Session().apply_job(job)
                if name == "check_vacuity":  # a method of the session
                    self.assertNotEqual(session.get_option("vacuity"),
                                        fr.Session().get_option("vacuity"))
                    continue
                self.assertEqual(getattr(session, name), value)
                default = fr.Session().apply_job(self.job())
                self.assertEqual(getattr(default, name), before)

    def test_set_option_takes_python_values(self):
        session = fr.Session()
        numbers = {"depth", "timeout_ms", "rlimit", "jobs", "max_loop_iterations",
                   "max_inline_depth"}
        for name in fr.Session.option_names():
            with self.subTest(option=name):
                values = ("spacer", "bmc") if name == "engine" else \
                    (3, 4) if name in numbers else (True, False)
                texts = set()
                for value in values:
                    session.set_option(name, value)
                    texts.add(session.get_option(name))
                    session.set_option(name, session.get_option(name))  # accepts its own output
                self.assertEqual(len(texts), 2)
                with self.assertRaises(ValueError):
                    session.set_option(name, "nonsense")
        with self.assertRaises(Exception):
            session.set_option("nope", 1)

    def test_design_settings(self):
        with tempfile.TemporaryDirectory() as inc:
            job = self.job()
            job.include_dirs = [inc]
            job.defines = ["EXTRA"]
            job.params = {"W": "7", "V": "-1.5"}
            job.top = "m"
            self.assertEqual((job.include_dirs, job.defines, job.top), ([inc], ["EXTRA"], "m"))
            self.assertEqual(job.params, {"W": "7", "V": "-1.5"})
            session = fr.Session().apply_job(job)
            self.assertEqual(session.include_dirs, [inc])
            self.assertTrue(session.elaborate())
            report = session.prove()
        self.assertEqual(report["p_extra"].status, fr.CheckStatus.PASS)
        self.assertEqual(report["p_ok"].status, fr.CheckStatus.FAIL)

        session = fr.Session().read(self.path).set_param("V", 1.2345678).set_param("W", 2)
        self.assertEqual(session.params, {"V": "1.2345678", "W": "2"})
        self.assertEqual(session.clear_params().params, {})

    def test_reset_settings(self):
        job = self.job()
        self.assertIsNone(job.reset_signal)
        self.assertIsNone(job.reset_active_low)
        with self.assertRaises(ValueError):
            job.reset_active_low = False
        job.reset_signal = "rst"
        self.assertTrue(job.reset_active_low)
        job.reset_active_low = False
        self.assertEqual((job.reset_signal, job.reset_active_low), ("rst", False))
        job.reset_signal = None
        self.assertIsNone(job.reset_active_low)
        # Without a reset value the counter starts anywhere, so the failure comes at once.
        _, inferred = self.proven()
        _, free = self.proven(auto_async_reset=False)
        self.assertEqual(inferred["p_bad"].cex.fail_cycle, 2)
        self.assertEqual(free["p_bad"].cex.fail_cycle, 0)

    def test_reports_and_traces(self):
        session, report = self.proven()
        self.assertIn("p_bad", report)
        self.assertNotIn("nope", report)
        with self.assertRaises(KeyError):
            report["nope"]
        self.assertIn("all_passed=False", repr(report))
        cex = report["p_bad"].cex
        self.assertIn("fail_cycle=2", repr(cex))
        self.assertIn("cycle=0", repr(cex.cycles[0]))
        table = session.format_trace(cex)
        self.assertEqual(len([ln for ln in table.splitlines() if "|" in ln]), 1 + 3)
        shown, hidden = session.signal_names(True), session.signal_names()
        self.assertLess(set(hidden), set(shown))
        self.assertEqual([s.name for s in session.signals()], shown)
        monitor = (set(shown) - set(hidden)).pop()
        self.assertNotIn(monitor, table)
        self.assertIn(monitor, session.format_trace(cex, True))
        self.assertIn("p_bad", session.dump_ir())

    def test_an_empty_session_has_no_results(self):
        session = fr.Session()
        self.assertEqual((session.signals(), session.signal_names()), ([], []))
        self.assertIsNone(session.top_module)
        with self.assertRaises(Exception):
            session.dump_ir()
        with self.assertRaises(Exception):
            session.prove()
        with self.assertRaises(Exception):
            session.export_smt()

    def test_written_scripts_match_the_exported_text(self):
        session, _ = self.proven()
        path = os.path.join(self.tmp.name, "out.smt2")
        for options in ({}, {"depth": 2}, {"property": "p_bad"}, {"enable_coi": False},
                        {"logic": "ALL"}, {"get_model": True}, {"format": fr.SmtFormat.CHC}):
            with self.subTest(options=options):
                text = session.export_smt(**options)
                session.write_smt(path, **options)
                self.assertEqual(Path(path).read_text(), text)
                self.assertEqual(text == session.export_smt(), not options)


if __name__ == "__main__":
    unittest.main()
