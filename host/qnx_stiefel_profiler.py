#!/usr/bin/env python3
"""
POLYDIM-QNX 8.0 Host Profiler & Telemetry Dashboard Generator
Parses JSONL telemetry emitted by pmtp_profiler_agent and mth_rt_vm running on QNX 8.0,
computes p50/p95/p99/max SCHED_FIFO jitter and Stiefel defect bounds, and renders a
standalone HTML5 dashboard with SVG charts.
"""

import argparse
import json
import math
import pathlib
import statistics
from typing import Any, Dict, List


def percentile(values: List[float], p: float) -> float:
    if not values:
        return 0.0
    s = sorted(values)
    idx = (len(s) - 1) * (p / 100.0)
    lo = int(math.floor(idx))
    hi = int(math.ceil(idx))
    if lo == hi:
        return s[lo]
    return s[lo] + (s[hi] - s[lo]) * (idx - lo)


def svg_polyline(values: List[float], width: int = 720, height: int = 180, color: str = "#38bdf8") -> str:
    if not values:
        return ""
    vmin = min(values)
    vmax = max(values)
    span = (vmax - vmin) if vmax > vmin else 1.0
    pts = []
    n = max(len(values) - 1, 1)
    for i, v in enumerate(values):
        x = 12 + (i / n) * (width - 24)
        y = (height - 16) - ((v - vmin) / span) * (height - 32)
        pts.append(f"{x:.1f},{y:.1f}")
    return (
        f'<svg viewBox="0 0 {width} {height}" width="100%" height="{height}" '
        f'style="background:#0f172a;border-radius:8px;border:1px solid #1e293b">'
        f'<polyline fill="none" stroke="{color}" stroke-width="2" points="{" ".join(pts)}" />'
        f'<text x="14" y="16" fill="#94a3b8" font-size="11">max={vmax:.3f}</text>'
        f'<text x="14" y="{height - 4}" fill="#94a3b8" font-size="11">min={vmin:.3f}</text>'
        f"</svg>"
    )


def analyze(input_path: pathlib.Path, out_html: pathlib.Path) -> Dict[str, Any]:
    samples: List[Dict[str, Any]] = []
    summary: Dict[str, Any] = {}
    mth_vm: Dict[str, Any] = {}

    for line in input_path.read_text(encoding="utf-8", errors="ignore").splitlines():
        line = line.strip()
        if not line.startswith("{"):
            continue
        try:
            obj = json.loads(line)
        except json.JSONDecodeError:
            continue
        if obj.get("type") == "sample":
            samples.append(obj)
        elif obj.get("type") == "summary":
            summary = obj
        elif obj.get("component") == "mth_rt_vm":
            mth_vm = obj

    jitters = [float(s["jitter_us"]) for s in samples]
    ipcs = [float(s["ipc_us"]) for s in samples]
    retracts = [float(s["retract_us"]) for s in samples]
    defects = [float(s["defect_after"]) for s in samples]
    overruns = sum(
        1
        for s in samples
        if int(s.get("overrun", 1 if float(s["jitter_us"]) > float(s.get("period_us", 2000)) else 0)) != 0
    )

    report = {
        "sample_count": len(samples),
        "deadline_overruns": overruns,
        "overrun_pct": round((overruns * 100.0 / len(samples)) if samples else 0.0, 2),
        "jitter_p50_us": round(percentile(jitters, 50), 3),
        "jitter_p95_us": round(percentile(jitters, 95), 3),
        "jitter_p99_us": round(percentile(jitters, 99), 3),
        "jitter_max_us": round(max(jitters) if jitters else 0.0, 3),
        "ipc_avg_us": round(statistics.mean(ipcs) if ipcs else 0.0, 3),
        "ipc_p99_us": round(percentile(ipcs, 99), 3),
        "retract_avg_us": round(statistics.mean(retracts) if retracts else 0.0, 3),
        "max_stiefel_defect": max(defects) if defects else 0.0,
        "summary": summary,
        "mth_rt_vm": mth_vm,
    }

    html = f"""<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<title>POLYDIM-QNX 8.0 Real-Time Manifold Telemetry</title>
<style>
  body {{ font-family: system-ui, -apple-system, sans-serif; background:#020617; color:#e2e8f0; margin:0; padding:24px; }}
  .wrap {{ max-width: 980px; margin: 0 auto; }}
  h1 {{ color:#38bdf8; margin-bottom:4px; }}
  .sub {{ color:#94a3b8; margin-top:0; }}
  .grid {{ display:grid; grid-template-columns: repeat(auto-fit, minmax(200px, 1fr)); gap:14px; margin:20px 0; }}
  .card {{ background:#0f172a; border:1px solid #1e293b; border-radius:10px; padding:16px; }}
  .label {{ font-size:12px; color:#94a3b8; text-transform:uppercase; letter-spacing:.05em; }}
  .val {{ font-size:24px; font-weight:700; color:#f8fafc; margin-top:6px; }}
  .ok {{ color:#4ade80; }}
  pre {{ background:#0f172a; border:1px solid #1e293b; border-radius:8px; padding:14px; overflow:auto; font-size:12px; }}
</style>
</head>
<body>
<div class="wrap">
  <h1>POLYDIM-QNX 8.0 Real-Time Manifold Suite</h1>
  <p class="sub">Native /dev/pmtp Resource Manager &middot; Zero-Copy shm_open_handle &middot; Mathesis RT C11 VM &middot; SCHED_FIFO Profiler</p>
  <div class="grid">
    <div class="card"><div class="label">Samples / Overruns</div><div class="val">{report["sample_count"]} / {report["deadline_overruns"]} ({report["overrun_pct"]}%)</div></div>
    <div class="card"><div class="label">SCHED_FIFO Jitter p50 / p99</div><div class="val">{report["jitter_p50_us"]} / {report["jitter_p99_us"]} &micro;s</div></div>
    <div class="card"><div class="label">Zero-Copy IPC Avg / p99</div><div class="val">{report["ipc_avg_us"]} / {report["ipc_p99_us"]} &micro;s</div></div>
    <div class="card"><div class="label">Max Stiefel Defect ||X&sup2;-I||</div><div class="val ok">{report["max_stiefel_defect"]:.3e}</div></div>
  </div>
  <h3>Zero-Copy /dev/pmtp IPC + Order-4 Polar Retraction Latency (&micro;s)</h3>
  {svg_polyline(ipcs, color="#38bdf8")}
  <h3>SCHED_FIFO Periodic Wake-Up Jitter (&micro;s)</h3>
  {svg_polyline(jitters, color="#4ade80")}
  <h3>Verified Raw Summary (QNX 8.0 Target)</h3>
  <pre>{json.dumps(report, indent=2)}</pre>
</div>
</body>
</html>
"""
    out_html.parent.mkdir(parents=True, exist_ok=True)
    out_html.write_text(html, encoding="utf-8")
    return report


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("input_jsonl", type=pathlib.Path)
    ap.add_argument("--out", type=pathlib.Path, default=pathlib.Path("docs/qnx_telemetry_dashboard.html"))
    args = ap.parse_args()
    rep = analyze(args.input_jsonl, args.out)
    print(json.dumps(rep, indent=2))
    print(f"DASHBOARD_WRITTEN: {args.out}")


if __name__ == "__main__":
    main()
