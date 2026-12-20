"""Rebuild comparison_builds/builds.json for xczu7ev from the archived ZCU104 reports.

Band sets, csim errors and the WMF_CUBE cycle counts are carried over from builds_xczu4cg.json.
Run make_build_comparison.py afterwards to redraw the figure.
"""
import json, re
from pathlib import Path
V = Path(__file__).resolve().parent.parent
old = json.loads((V/"comparison_builds/builds_xczu4cg.json").read_text())
assert old["device"].startswith("xczu4cg")
tot = {"LUT":230400,"FF":460800,"DSP":1728,"BRAM36":312,"URAM":96}
dirs = ["WMF_CUBE/results_zcu104_100MHz","WMF_CUBE_SWIR50/results_zcu104_100MHz","WMF_CUBE_SWIR50/results_zcu104_200MHz"]
fmax = [136.99,136.99,273.97]
out = dict(old, device="xczu7ev-ffvc1156-2-e", board="ZCU104", device_totals=tot)
out["notes"] = ["scene time = first-column cycles + 1241 x column interval (xsim, zero-latency memory model)",
 "WMF_CUBE cycles were simulated on the xczu4cg build, not re-simulated for xczu7ev (cycles_source)",
 "power = Vivado report_power after route, vectorless (default toggle rates), confidence Medium",
 "BRAM18 = HLS 'BRAM' count (18 Kb blocks); utilisation uses 312 RAMB36 tiles"]
out["builds"] = []
for b, d, f in zip(old["builds"], dirs, fmax):
    d = V/d; b = dict(b); b["reports"] = str(d.relative_to(V)); b["hls_fmax_mhz"] = f
    b["component"] = b["component"].split(" (")[0]
    e = (d/"export_impl.rpt").read_text(); p = next(d.glob("*power_routed.rpt")).read_text()
    assert "xczu7ev" in e and "xczu7ev" in p and "Timing was met" in e
    g = lambda pat, t: float(re.search(pat, t, re.M).group(1))
    for k, n in [("LUT","LUT"),("FF","FF"),("DSP","DSP"),("BRAM18","BRAM"),("URAM","URAM")]: b[k] = int(g(rf"^{n}:\s+(\d+)", e))
    b["post_synth_ns"] = g(r"Post-Synthesis \| ([\d.]+)", e); b["post_route_ns"] = g(r"Post-Route\s+\| ([\d.]+)", e)
    b["power_w"] = g(r"Total On-Chip Power \(W\)\s+\| ([\d.]+)", p); b["dynamic_w"] = g(r"Dynamic \(W\)\s+\| ([\d.]+)", p)
    s = d/"run_sim.out"
    if s.exists():
        t = s.read_text(); assert re.search("^PASS", t, re.M)
        b["first_column_cycles"] = int(g(r"column 0 finished at cycle (\d+)", t)); b["interval_cycles"] = int(g(r"column 0 -> 1: (\d+)", t))
        b["rtl_max_abs_vs_int16"] = g(r"int16.*max\|d\| (\S+)", t); b["rtl_max_abs_vs_float64"] = g(r"float64.*max\|d\| (\S+)", t)
        b["cycles_source"] = "xczu7ev RTL sim"; b["xsim_wall"] = {10:"39 min",5:"40 min"}[b["clock_ns"]]
    else: b["cycles_source"] = "xczu4cg RTL sim"
    c = b["first_column_cycles"] + 1241*b["interval_cycles"]
    b.update(scene_cycles=c, column_ms=round(b["interval_cycles"]*b["clock_ns"]/1e6,4), scene_seconds=round(c*b["clock_ns"]/1e9,4),
      scene_joules=round(c*b["clock_ns"]/1e9*b["power_w"],3), max_clock_mhz=round(1000/b["post_route_ns"],1))
    b["utilisation_percent"] = {"LUT":100*b["LUT"]/tot["LUT"],"FF":100*b["FF"]/tot["FF"],"DSP":100*b["DSP"]/tot["DSP"],
      "BRAM":100*b["BRAM18"]/2/tot["BRAM36"],"URAM":100*b["URAM"]/tot["URAM"]}
    out["builds"].append(b)
    print({k:v for k,v in b.items() if k not in("wavelength_nm",)})
(V/"comparison_builds/builds.json").write_text(json.dumps(out, indent=2)+"\n")
