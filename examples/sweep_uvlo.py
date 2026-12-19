#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Interactive Python example: staged elaboration, BMC proof, and waveform extraction.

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

    print(f"Elaborated top module: {session.top_module} (depth={session.depth})")
    report = session.prove()
    for res in report.results:
        print(f"  {res}")
        if res.cex is not None:
            wf = fr.cex_to_waveforms(session.signal_names(), res.cex)
            print(f"    fail_cycle={res.cex.fail_cycle}")
            print(f"    vdd:        {[round(v, 4) for v in wf['vdd']]}")
            print(f"    comp_low:   {wf['comp_low']}")
            print(f"    uvlo_rst_n: {wf['uvlo_rst_n']}")


if __name__ == "__main__":
    main()
