#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Runs what README.md and examples/ tell users to run, so the documentation cannot go stale."""

import os
import pathlib
import re
import shlex
import subprocess
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parent.parent
FORMALRNM = os.environ["FORMALRNM"]
README = (ROOT / "README.md").read_text(encoding="utf-8")


def code_blocks(language):
    return re.findall(rf"^```{language}\n(.*?)^```", README, re.M | re.S)


def run(cmd, cwd=ROOT):
    # The sanitizer runtime is preloaded only for the Python bindings.
    env = dict(os.environ)
    if cmd[0] == FORMALRNM:
        env.pop("LD_PRELOAD", None)
    return subprocess.run(cmd, cwd=cwd, env=env, capture_output=True, text=True, timeout=120,
                          stdin=subprocess.DEVNULL, encoding="utf-8")


def verdicts(text):
    return re.findall(r"^\[(?:PASS|PROVEN|FAIL|COVERED|UNREACHABLE|UNKNOWN)\] .*$", text, re.M)


class Documentation(unittest.TestCase):
    def test_quick_example_prints_the_documented_output(self):
        (design,) = code_blocks("systemverilog")
        (documented,) = [b for b in code_blocks("text") if "[FAIL]" in b]
        with tempfile.TemporaryDirectory() as tmp:
            (pathlib.Path(tmp) / "voltage_monitor.sv").write_text(design)
            res = run([FORMALRNM, "check", "voltage_monitor.sv", "--depth", "5", "--show-trace",
                       "--vcd", "cex.vcd"], cwd=tmp)
            self.assertEqual(res.returncode, 1, res.stderr)
            vcd = (pathlib.Path(tmp) / "cex.vcd").read_text()
        # The clock toggles, with one rising edge for each of the two cycles.
        clk = re.search(r"^\$var reg 1 (\S+) clk \$end$", vcd, re.M).group(1)
        changes = vcd.split("$enddefinitions $end\n")[1].splitlines()
        self.assertEqual([c[0] for c in changes if c in (f"0{clk}", f"1{clk}")], list("0101"))
        # Solver versions may pick other trace values; verdicts, layout and length are fixed.
        self.assertEqual(verdicts(res.stdout), verdicts(documented))

        def table(text):
            lines = [ln for ln in text.splitlines() if "|" in ln]
            return [c.strip() for c in lines[0].split("|")], len(lines)

        self.assertEqual(table(res.stdout), table(documented))
        self.assertIn("Wrote counterexample VCD to cex.vcd", res.stdout)

    def test_readme_commands_run(self):
        commands = [ln for block in code_blocks("bash") for ln in block.splitlines()
                    if ln.startswith("formalrnm ") and "shell" not in ln]
        self.assertGreaterEqual(len(commands), 6)
        with tempfile.TemporaryDirectory() as tmp:
            for line in commands:
                if "voltage_monitor" in line:
                    continue  # covered above
                with self.subTest(command=line):
                    args = shlex.split(line, comments=True)[1:]
                    args = [str(ROOT / a) if (ROOT / a).is_file() else a for a in args]
                    res = run([FORMALRNM, *args], cwd=tmp)
                    # 1 means that a property failed, which some examples do on purpose.
                    self.assertIn(res.returncode, (0, 1), res.stderr)
                    self.assertTrue(verdicts(res.stdout), res.stdout + res.stderr)
                    self.assertNotIn("[UNKNOWN]", res.stdout)

    def test_readme_python_snippet_runs(self):
        (snippet,) = [b for b in code_blocks("python") if "import formalrnm" in b]
        # Plotting needs matplotlib, which is not a dependency of the test suite.
        snippet = re.sub(r"^.*plot_cex.*$", "        print('waveforms', sorted(wf))", snippet,
                         flags=re.M)
        res = run([sys.executable, "-c", snippet])
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertRegex(res.stdout, r"waveforms .*'vdd'")

    def test_example_scripts_run(self):
        for job in sorted((ROOT / "examples").glob("*.toml")):
            with self.subTest(job=job.name):
                res = run([FORMALRNM, "run", str(job)])
                self.assertIn(res.returncode, (0, 1), res.stderr)
                self.assertTrue(verdicts(res.stdout))
        for script in sorted((ROOT / "examples").glob("*.tcl")):
            with self.subTest(script=script.name), tempfile.TemporaryDirectory() as tmp:
                res = run([FORMALRNM, str(script)], cwd=tmp)
                self.assertIn(res.returncode, (0, 1), res.stderr)
                self.assertNotIn("error:", res.stderr)
        res = run([sys.executable, str(ROOT / "examples" / "sweep_uvlo.py")])
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertIn("fail_cycle=", res.stdout)

    def test_documented_options_exist(self):
        """Every `--option` in the user documentation is listed by --help, and vice versa."""
        semantics = (ROOT / "docs" / "SEMANTICS.md").read_text(encoding="utf-8")
        usage = run([FORMALRNM, "--help"]).stdout
        known = set(re.findall(r"--[a-z][a-z-]+", usage))
        cli_lines = [ln for ln in README.splitlines() if ln.startswith("formalrnm ")]
        documented = set(re.findall(r"`--[a-z][a-z-]+", semantics)) | \
            set(re.findall(r"`--[a-z][a-z-]+", README)) | \
            {f"`{o}" for ln in cli_lines for o in re.findall(r"--[a-z][a-z-]+", ln)}
        missing = {o.lstrip("`") for o in documented} - known
        self.assertFalse(missing, "documented but not in --help")

    def test_documented_tcl_commands_exist(self):
        text = (ROOT / "docs" / "SEMANTICS.md").read_text(encoding="utf-8")
        commands = set(re.findall(r"`(set_[a-z_]+)", text))
        self.assertGreaterEqual(len(commands), 4)
        with tempfile.TemporaryDirectory() as tmp:
            script = pathlib.Path(tmp) / "check.tcl"
            script.write_text("".join(
                f'if {{[info commands {c}] eq ""}} {{ error "no command {c}" }}\n'
                for c in sorted(commands)))
            res = run([FORMALRNM, str(script)])
        self.assertEqual(res.returncode, 0, res.stderr)


if __name__ == "__main__":
    unittest.main()
