# WMF_CUBE vs WMF_CUBE_SWIR50 at 100 MHz and 200 MHz

Three builds of the whole-cube int16 wide matched filter (five-stage column dataflow pipeline), all for the
**ZCU104 board (xczu7ev-ffvc1156-2-e)**, Vitis HLS / Vivado 2025.2, same EMIT scene
(`EMIT_L1B_RAD_001_20240217T052731_2404804_010`, 1280 rows × 1242 columns).

| build | component | bands | clock target |
|---|---|---|---|
| **WMF_CUBE @ 100 MHz** | `WMF_CUBE/` | 188 (977–2441 nm, no 1260–1330 nm water gap) | 10 ns |
| **SWIR50 @ 100 MHz** | `WMF_CUBE_SWIR50/results_xczu4cg_100MHz/` (sources), same code built for xczu7ev | 50 (2123–2486 nm, EMIT bands 234–283) | 10 ns |
| **SWIR50 @ 200 MHz** | `WMF_CUBE_SWIR50/` (current) | 50 | 5 ns |

WMF_CUBE has not been built at 200 MHz.

**WMF_CUBE time and energy (marked †) use cycle counts simulated on the earlier xczu4cg build.** Its RTL simulation
takes over 6 hours and was not repeated for this part. HLS schedules its covariance stage 0.11% shorter and its solve
stage 0.09% shorter here, so the effect should be about 0.1%. Both SWIR50 builds were re-simulated.

![Time, energy and utilisation of the three builds](comparison_builds/build_comparison.png)

## Summary

| | WMF_CUBE @ 100 MHz | SWIR50 @ 100 MHz | SWIR50 @ 200 MHz |
|---|---|---|---|
| **time per scene** | 15.03 s † | 2.53 s | **1.38 s** |
| speed-up vs WMF_CUBE | 1× | 5.9× | **10.9×** |
| **energy per scene** (estimate) | 21.5 J † | 3.6 J | **3.5 J** |
| post-route clock period | 6.088 ns (met) | 6.209 ns (met) | 4.445 ns (met) |
| highest clock by post-route timing | 164 MHz | 161 MHz | 225 MHz |
| correctness, RTL vs Python int16 | PASS, max\|d\| 3.8e-11 † | PASS, max\|d\| 4.5e-12 | PASS, max\|d\| 4.5e-12 |

## Speed (Vivado xsim of the synthesised RTL, 2-column test cube)

| | WMF_CUBE @ 100 MHz † | SWIR50 @ 100 MHz | SWIR50 @ 200 MHz |
|---|---|---|---|
| first column done (pipeline fill) | 3,259,259 cycles | 564,315 cycles | 620,392 cycles |
| column interval (steady state) | 1,208,613 cycles | 203,624 cycles | 221,625 cycles |
| time per column | 12.09 ms | 2.04 ms | 1.11 ms |
| bottleneck stage | `stage_solve` (Cholesky, ~B³/6) | `stage_covariance` | `stage_covariance` |
| whole scene, cycles | 1.503e9 | 2.533e8 | 2.757e8 |
| **whole scene, time** | **15.03 s** | **2.53 s** | **1.38 s** |
| xsim wall time | 6 h 19 min | 39 min | 40 min |

Whole scene = first column + 1241 × column interval. The testbench memory answers with zero latency, so on the
board these are lower bounds if DDR cannot keep up.

At 200 MHz the cycle count is 9% higher than at 100 MHz: the floating-point cores are deeper at 5 ns (double add
5 → 9 cycles, multiply 5 → 10, divide 22 → 59, sqrt 21 → 57) and the per-row pipelines drain every row. The
doubled clock still gives 1.84× less time.

## Resources and timing (Vivado place & route, `vitis-run --impl`)

| | WMF_CUBE @ 100 MHz | SWIR50 @ 100 MHz | SWIR50 @ 200 MHz | device |
|---|---|---|---|---|
| LUT | 44,242 (19.2%) | 45,707 (19.8%) | 53,042 (23.0%) | 230,400 |
| FF | 35,884 (7.8%) | 37,379 (8.1%) | 74,628 (16.2%) | 460,800 |
| DSP | 105 (6.1%) | 101 (5.8%) | 125 (7.2%) | 1,728 |
| BRAM (RAMB36 tiles) | 25 (8.0%) | 5 (1.6%) | 5 (1.6%) | 312 |
| URAM | 37 (38.5%) | 33 (34.4%) | 33 (34.4%) | 96 |
| HLS estimated Fmax | 137 MHz | 137 MHz | 274 MHz | |
| post-synthesis / post-route period | 5.133 / 6.088 ns | 4.471 / 6.209 ns | 3.280 / 4.445 ns | |
| power, total (dynamic) | 1.430 W (0.831) | 1.435 W (0.836) | 2.545 W (1.940) | |

- **188 → 50 bands** shrinks only the memories (BRAM 25 → 5 tiles, URAM 37 → 33). The logic stays the same size:
  the 32 int16 MAC lanes, the float64 operators and the five AXI masters do not depend on the band count. URAM
  stays high because the covariance accumulator is split into 32 banks (one per lane), one URAM each, although a
  50 × 50 accumulator fills a tiny fraction of them.
- **100 → 200 MHz** costs +16% LUT, 2× FF and +24 DSP (deeper floating-point pipelines) and 1.8× the power, for
  1.84× less time. Energy per scene is therefore about the same (3.6 J vs 3.5 J).
- These are the kernels alone, without the Zynq processing system, AXI interconnect or DDR controller of a full
  ZCU104 design, and nothing has been run on the board.
- Power is Vivado's vectorless estimate (default toggle rates, confidence "Medium"), so the energy figures are
  rough and only comparable with each other.

## Compared with the earlier xczu4cg-sfvc784-1-e builds

Same C++ code; only the part changed. Full earlier tables: `comparison_builds/COMPARISON_xczu4cg.md`.

| | WMF_CUBE @ 100 MHz | SWIR50 @ 100 MHz | SWIR50 @ 200 MHz |
|---|---|---|---|
| time per scene, xczu4cg → ZCU104 | 15.03 s → 15.03 s † | 2.55 → 2.53 s | 1.44 → 1.38 s |
| post-route period | 7.344 → 6.088 ns | 6.359 → 6.209 ns | 4.198 → 4.445 ns |
| LUT used | 50% → 19% | 52% → 20% | 60% → 23% |
| URAM used | 77% → 39% | 69% → 34% | 69% → 34% |
| total power | 1.126 → 1.430 W | 1.169 → 1.435 W | 2.215 → 2.545 W |

At a fixed clock the larger part barely changes the speed; the small gain comes from shorter floating-point
pipelines. Its benefit is free area. Most of the extra power is static (about 0.6 W instead of 0.33 W).

## What changed for 200 MHz (SWIR50)

| change | why |
|---|---|
| `clock=5ns` | target |
| `WMF_PARTIAL_SUMS` 8 → 16 | dot products rotate through interleaved partial sums; a double add takes 9 cycles at 5 ns on this part (12 on the xczu4cg), and with 8 sums HLS chained the add into a 21.6 ns path |
| covariance loop counters `int` → `ap_uint<8>` | `first / 32` on a signed int was a 4.6 ns subtract/select chain (xczu4cg); unsigned it is a bit slice |
| score: `sum * (1 / denominator)`, one divide per column | a 59-cycle divide per row made `stage_score` the bottleneck (218 cycles/row, xczu4cg) |

Retargeting the 100 MHz code to 5 ns without these changes gives an estimated Fmax of 46 MHz (measured on the
xczu4cg, where these changes were developed).

## Accuracy

Each build is checked against the Python WMF (`wmf_utils.AT_MF_select_window_alt`) on its own band set; the
pass/fail tolerance is 1e-6 + 1e-4·|reference| per pixel against the int16-covariance reference.

| | WMF_CUBE @ 100 MHz | SWIR50 @ 100 MHz | SWIR50 @ 200 MHz |
|---|---|---|---|
| csim, 16 columns (18,900 valid px), max\|d\| vs int16 | 8.4e-11, PASS | 4.5e-12, PASS | 4.5e-12, PASS |
| xsim RTL, 2 columns (2,260 valid px), max\|d\| vs int16 | 3.8e-11, PASS † | 4.5e-12, PASS | 4.5e-12, PASS |
| xsim RTL, max\|d\| vs float64 (int16 quantisation) | 3.1e-3 † | 2.9e-4 | 2.9e-4 |
| fill mask identical | yes | yes | yes |

The csim rows test the C++ code, which does not depend on the part, so they were not repeated.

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

- `comparison_builds/builds.json`: the numbers for the three ZCU104 builds, plus derived values.
  `comparison_builds/update_builds.py` fills it from the reports below, `make_build_comparison.py` draws the figure.
- ZCU104 reports: `WMF_CUBE/results_zcu104_100MHz/`, `WMF_CUBE_SWIR50/results_zcu104_100MHz/`,
  `WMF_CUBE_SWIR50/results_zcu104_200MHz/` (synthesis, place & route, timing, utilisation, power; `run_sim.out` is
  the RTL simulation, SWIR50 only).
- xczu4cg reports: the matching `results_xczu4cg_*` folders, `comparison_builds/builds_xczu4cg.json`,
  `comparison_builds/COMPARISON_xczu4cg.md`.
