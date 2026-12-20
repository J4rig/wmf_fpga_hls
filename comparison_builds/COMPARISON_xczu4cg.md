# WMF_CUBE vs WMF_CUBE_SWIR50 at 100 MHz and 200 MHz

Three builds of the whole-cube int16 wide matched filter (five-stage column dataflow pipeline), all on the
**xczu4cg-sfvc784-1-e**, Vitis HLS / Vivado 2025.2, same EMIT scene
(`EMIT_L1B_RAD_001_20240217T052731_2404804_010`, 1280 rows × 1242 columns).

| build | component | bands | clock target |
|---|---|---|---|
| **WMF_CUBE @ 100 MHz** | `WMF_CUBE/` | 188 (977–2441 nm, no 1260–1330 nm water gap) | 10 ns |
| **SWIR50 @ 100 MHz** | `WMF_CUBE_SWIR50/results_xczu4cg_100MHz/` | 50 (2123–2486 nm, EMIT bands 234–283) | 10 ns |
| **SWIR50 @ 200 MHz** | `WMF_CUBE_SWIR50/results_xczu4cg_200MHz/` | 50 | 5 ns |

WMF_CUBE has not been built at 200 MHz.

![Time, energy and utilisation of the three builds](build_comparison_xczu4cg.png)

## Summary

| | WMF_CUBE @ 100 MHz | SWIR50 @ 100 MHz | SWIR50 @ 200 MHz |
|---|---|---|---|
| **time per scene** | 15.03 s | 2.55 s | **1.44 s** |
| speed-up vs WMF_CUBE | 1× | 5.9× | **10.4×** |
| **energy per scene** (estimate) | 16.9 J | **3.0 J** | 3.2 J |
| post-route clock period | 7.344 ns (met) | 6.359 ns (met) | 4.198 ns (met) |
| highest clock the routed design meets | 136 MHz | 157 MHz | 238 MHz |
| correctness, RTL vs Python int16 | PASS, max\|d\| 3.8e-11 | PASS, max\|d\| 4.5e-12 | PASS, max\|d\| 4.5e-12 |

## Speed (Vivado xsim of the synthesised RTL, 2-column test cube)

| | WMF_CUBE @ 100 MHz | SWIR50 @ 100 MHz | SWIR50 @ 200 MHz |
|---|---|---|---|
| first column done (pipeline fill) | 3,259,259 cycles | 569,012 cycles | 659,691 cycles |
| column interval (steady state) | 1,208,613 cycles | 204,905 cycles | 231,866 cycles |
| time per column | 12.09 ms | 2.05 ms | 1.16 ms |
| bottleneck stage | `stage_solve` (Cholesky, ~B³/6) | `stage_covariance` | `stage_covariance` (183 cycles/row) |
| whole scene, cycles | 1.503e9 | 2.549e8 | 2.884e8 |
| **whole scene, time** | **15.03 s** | **2.55 s** | **1.44 s** |
| xsim wall time | 6 h 19 min | 1 h 11 min (CPU shared with implementation) | 42 min |

Whole scene = first column + 1241 × column interval. The testbench memory answers with zero latency, so on the
board these are lower bounds if DDR cannot keep up.

At 200 MHz the cycle count is 13% higher than at 100 MHz: the floating-point cores are deeper at 5 ns (double add
5 → 12 cycles, multiply 6 → 10, divide 22 → 59, sqrt 30 → 57) and the per-row pipelines drain every row. The
doubled clock still gives 1.77× less time.

## Resources and timing (Vivado place & route, `vitis-run --impl`)

| | WMF_CUBE @ 100 MHz | SWIR50 @ 100 MHz | SWIR50 @ 200 MHz | device |
|---|---|---|---|---|
| LUT | 43,887 (50.0%) | 45,532 (51.8%) | 52,999 (60.3%) | 87,840 |
| FF | 37,391 (21.3%) | 39,099 (22.3%) | 78,713 (44.8%) | 175,680 |
| DSP | 105 (14.4%) | 101 (13.9%) | 125 (17.2%) | 728 |
| BRAM (RAMB36 tiles) | 25 (19.5%) | 5 (3.9%) | 5 (3.9%) | 128 |
| URAM | 37 (77.1%) | 33 (68.8%) | 33 (68.8%) | 48 |
| HLS estimated Fmax | 136 MHz | 136 MHz | 254 MHz | |
| post-synthesis / post-route period | 5.953 / 7.344 ns | 5.116 / 6.359 ns | 3.057 / 4.198 ns | |
| power, total (dynamic) | 1.126 W (0.799) | 1.169 W (0.843) | 2.215 W (1.881) | |

- **188 → 50 bands** shrinks only the memories (BRAM 25 → 5 tiles, URAM 37 → 33). The logic stays the same size:
  the 32 int16 MAC lanes, the float64 operators and the five AXI masters do not depend on the band count. URAM
  stays high because the covariance accumulator is split into 32 banks (one per lane), one URAM each, although a
  50 × 50 accumulator fills a tiny fraction of them.
- **100 → 200 MHz** costs +16% LUT, 2× FF and +24 DSP (deeper floating-point pipelines) and 1.9× the power, for
  1.77× less time. Energy per scene is therefore about the same (3.0 J vs 3.2 J).
- Power is Vivado's vectorless estimate (default toggle rates, confidence "Medium"), so the energy figures are
  rough and only comparable with each other.

## What changed for 200 MHz (SWIR50)

| change | why |
|---|---|
| `clock=5ns` | target |
| `WMF_PARTIAL_SUMS` 8 → 16 | dot products rotate through interleaved partial sums; a double add takes 12 cycles at 5 ns, and with 8 sums HLS chained the add into a 21.6 ns path |
| covariance loop counters `int` → `ap_uint<8>` | `first / 32` on a signed int was a 4.6 ns subtract/select chain; unsigned it is a bit slice |
| score: `sum * (1 / denominator)`, one divide per column | a 59-cycle divide per row made `stage_score` the bottleneck (218 cycles/row) |

Retargeting the 100 MHz code to 5 ns without these changes gives an estimated Fmax of 46 MHz.

## Accuracy

Each build is checked against the Python WMF (`wmf_utils.AT_MF_select_window_alt`) on its own band set; the
pass/fail tolerance is 1e-6 + 1e-4·|reference| per pixel against the int16-covariance reference.

| | WMF_CUBE @ 100 MHz | SWIR50 @ 100 MHz | SWIR50 @ 200 MHz |
|---|---|---|---|
| csim, 16 columns (18,900 valid px), max\|d\| vs int16 | 8.4e-11, PASS | 4.5e-12, PASS | 4.5e-12, PASS |
| xsim RTL, 2 columns (2,260 valid px), max\|d\| vs int16 | 3.8e-11, PASS | 4.5e-12, PASS | 4.5e-12, PASS |
| xsim RTL, max\|d\| vs float64 (int16 quantisation) | 3.1e-3 | 2.9e-4 | 2.9e-4 |
| fill mask identical | yes | yes | yes |

SWIR50 100 MHz vs 200 MHz C models on the whole scene: identical fill mask, max\|d\| 4.6e-14 over 1,589,760
pixels (only the summation order and the reciprocal differ).

## Scores: 188 bands vs 50 bands (whole scene, C models)

The band count changes the filter itself, so these maps are not expected to be equal
(`compare_wmf_cube_vs_swir50.py`, figure in `comparison_wmf_cube_vs_swir50/comparison.png`).

| | 188 bands | 50 bands |
|---|---|---|
| background noise (robust σ) | 0.048 | 0.073 (1.54×) |
| mean of the 50 strongest pixels / σ | 15.0 | 14.8 |
| correlation, all 1.59 M valid pixels | r = 0.63 | |
| correlation, pixels > 8σ / plume region | r = 0.73 / r = 0.82 | |

The 50-band filter detects the main plume about as strongly relative to its noise, but its background is 1.5×
noisier and shows more surface-correlated structure.

## Sources

- `comparison_builds/builds_xczu4cg.json`: every number above for the three builds, plus derived values;
  `comparison_builds/make_build_comparison.py` draws the figure from it.
- Reports: `WMF_CUBE/results_xczu4cg_100MHz/` (WMF_CUBE), `WMF_CUBE_SWIR50/results_xczu4cg_100MHz/` (SWIR50 100 MHz),
  `WMF_CUBE_SWIR50/results_xczu4cg_200MHz/` (SWIR50 200 MHz). The SWIR50 100 MHz power figure comes from a
  rebuild of `results_xczu4cg_100MHz/` that reproduced the original implementation exactly (same LUT/FF counts and timing).
- RTL sim logs: `run_sim.out` in the same folders.
