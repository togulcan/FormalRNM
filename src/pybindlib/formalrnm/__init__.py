# SPDX-License-Identifier: MIT
"""FormalRNM Python scripting and interactive analysis interface."""

from __future__ import annotations

from fractions import Fraction
import re
from typing import Any, Mapping, Sequence

from ._formalrnm import (
    CheckReport,
    CheckStatus,
    Counterexample,
    Engine,
    FloatReplay,
    JobConfig,
    PropertyKind,
    PropertyResult,
    PropertyVacuity,
    Session,
    SessionState,
    Signal,
    SignalKind,
    SmtFormat,
    Sort,
    TraceCycle,
    TraceValue,
    VacuityReport,
    __version__,
    load_job,
    parse_job_toml,
)

__all__ = [
    "CheckReport",
    "CheckStatus",
    "Counterexample",
    "Engine",
    "FloatReplay",
    "JobConfig",
    "PropertyKind",
    "PropertyResult",
    "PropertyVacuity",
    "Session",
    "SessionState",
    "Signal",
    "SignalKind",
    "SmtFormat",
    "Sort",
    "TraceCycle",
    "TraceValue",
    "VacuityReport",
    "__version__",
    "cex_to_waveforms",
    "load_job",
    "parse_job_toml",
    "parse_sv_value",
    "plot_cex",
]

_SV_INT_RE = re.compile(r"^\s*\d*'([bBoOdDhH])([0-9a-fA-F_]+)\s*$")
# A trace shows a fraction without a short exact decimal as `1/3 (~0.333333)`.
_FRAC_RE = re.compile(r"^\s*([-+]?\d+)\s*/\s*(\d+)\s*(?:\(~[^)]*\)\s*)?$")
# An irrational number is shown as `~1.41421 (irrational)`.
_IRRATIONAL_RE = re.compile(r"^\s*~(\S+) \(irrational\)\s*$")


def parse_sv_value(raw: str) -> float | int | str:
    """Convert a formatted SystemVerilog/Z3 value string into a Python number."""
    m = _SV_INT_RE.match(raw)
    if m:
        base_ch = m.group(1).lower()
        digits = m.group(2).replace("_", "")
        base = {"b": 2, "o": 8, "d": 10, "h": 16}[base_ch]
        return int(digits, base)

    m = _FRAC_RE.match(raw)
    if m:
        return float(Fraction(int(m.group(1)), int(m.group(2))))

    m = _IRRATIONAL_RE.match(raw)
    if m:
        return float(m.group(1))

    try:
        return float(raw)
    except ValueError:
        return raw


def _extract_value(val: TraceValue, *, parse_numbers: bool) -> Any:
    if not parse_numbers:
        return str(val)
    if val.is_real:
        return val.approx
    u = val.as_uint()
    if u is not None:
        return u
    try:
        return int(val.bits, 2)
    except ValueError:
        return str(val)


def cex_to_waveforms(
    signal_names: Sequence[str],
    cex: Counterexample,
    *,
    parse_numbers: bool = True,
) -> dict[str, list[Any]]:
    """Convert a ``Counterexample`` into a column-oriented waveform dictionary.

    Returns ``{"cycle": [0, 1, ...], "<sig>": [v0, v1, ...], ...}``, ready to
    pass directly to ``matplotlib`` or ``pandas.DataFrame``.
    """
    waveforms: dict[str, list[Any]] = {"cycle": []}
    for name in signal_names:
        waveforms[name] = []

    for row in cex.cycles:
        waveforms["cycle"].append(row.cycle)
        for idx, name in enumerate(signal_names):
            if idx < len(row.values):
                waveforms[name].append(
                    _extract_value(row.values[idx], parse_numbers=parse_numbers)
                )
            else:
                waveforms[name].append(None)

    return waveforms


def plot_cex(
    waveforms: Mapping[str, Sequence[Any]],
    signals: Sequence[str] | None = None,
    *,
    title: str = "FormalRNM Counterexample",
    save_path: str | None = None,
):
    """Plot mixed-signal counterexample waveforms using matplotlib (optional dep)."""
    import matplotlib.pyplot as plt  # lazy import so matplotlib stays optional

    cycles = waveforms["cycle"]
    names = list(signals) if signals is not None else [k for k in waveforms if k != "cycle"]
    if not names:
        raise ValueError("no signals to plot")

    fig, axes = plt.subplots(len(names), 1, sharex=True, figsize=(8, 2.0 * len(names)))
    if len(names) == 1:
        axes = [axes]

    for ax, name in zip(axes, names):
        ys = waveforms[name]
        if all(isinstance(v, int) for v in ys):
            ax.step(cycles, ys, where="post")
        else:
            ax.plot(cycles, ys, marker="o")
        ax.set_ylabel(name)
        ax.grid(True, alpha=0.3)

    axes[-1].set_xlabel("Cycle")
    fig.suptitle(title)
    fig.tight_layout()

    if save_path:
        fig.savefig(save_path)
    return fig, axes
