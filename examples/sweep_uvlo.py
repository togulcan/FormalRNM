#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Interactive Python example: staged elaboration & parameter sweep on UVLO monitor.

Run from the repo root after building:
    PYTHONPATH=build/python python3 examples/sweep_uvlo.py
"""

from pathlib import Path
import formalrnm as fr


def main() -> None:
    repo = Path(__file__).resolve().parent.parent
    job = fr.load_job(str(repo / "examples" / "uvlo_monitor.toml"))

    session = fr.Session()
    session.apply_job(job)

    if not session.elaborate():
        raise SystemExit(f"Elaboration failed:\n{session.diagnostics}")

    print(f"Elaborated top module: {session.top_module}")
    print(f"Configured depth:      {session.depth}")
    print(f"State:                 {session.state}")

    # Once lower.cpp and bmc.cpp are implemented, you can interactively prove
    # properties, sweep depths/defines, and plot real counterexample waveforms:
    #
    #   report = session.prove()
    #   for res in report.results:
    #       print(res)
    #       if res.cex:
    #           wf = fr.cex_to_waveforms(session.signal_names(), res.cex)
    #           print("vdd waveform:", wf["vdd"])
    #           fr.plot_cex(wf, signals=["vdd", "comp_low", "uvlo_rst_n"],
    #                       save_path="uvlo_cex.png")


if __name__ == "__main__":
    main()
