# WMF_CUBE_SWIR50 – whole-cube int16 WMF on the 50 SWIR bands (2122–2488 nm)

Same kernel as `../WMF_CUBE` (five-stage column dataflow pipeline, int16 covariance with 48-bit accumulators,
right-looking Cholesky + triangular solves in float64, `#pragma HLS DATAFLOW`), but it processes only the
**50 EMIT bands with 2122 nm ≤ λ ≤ 2488 nm** (EMIT band indices 234–283, 2123.0–2485.5 nm) instead of the
188 extended-WMF bands (975–2445 nm without the 1260–1330 nm water gap).

Changes relative to WMF_CUBE (nothing else differs):

| | WMF_CUBE | WMF_CUBE_SWIR50 |
|---|---|---|
| top function | `wmf_cube` | `wmf_cube_swir50` (distinct name so both IPs can be in one block design) |
| `WMF_BANDS` | 188 | 50 |
| band selection (Python) | `extended_bool_wavelengths` | `swir_band_indices`: 2122 ≤ λ ≤ 2488 nm, asserts 50 bands |
| FIFO depths spectrum / mean / weights | 188 / 376 / 376 | 50 / 100 / 100 |
| loop trip-count hints, m_axi depths | for 188 bands | for 50 bands |
| clock (`hls_config.cfg`) | 10 ns (100 MHz) | **5 ns (200 MHz)** |
| `WMF_PARTIAL_SUMS` (interleaved double partial sums, ≥ dadd latency) | 8 | 16 (dadd takes 9 cycles at 5 ns on xczu7ev, 12 on xczu4cg) |
| covariance_update loop counters | `int` | `ap_uint<8>` (`first / 32` becomes a bit slice; the signed divide chain was 4.6 ns) |
| score per row | `sum / denominator` | `sum * (1 / denominator)`, one divide per column (a 59-cycle divide per row made stage_score the bottleneck at 5 ns; differs by ≤ ~1 ulp) |

The 100 MHz version (10 ns, 8 partial sums, `int` counters, divide per row) and its reports are kept in
`results_xczu4cg_100MHz/`.

The part is now **xczu7ev-ffvc1156-2-e (ZCU104 board)**; the design was developed on the xczu4cg-sfvc784-1-e.

## Interface

As WMF_CUBE, with 50 bands: `radiance_*` float32 `[1280][num_cols][50]` (the same buffer four times),
`target_spectrum` float64 `[50]`, `scores` float64 `[1280][num_cols]`, `num_cols`. AXI-Lite register offsets are
the same as WMF_CUBE.

## Files

| file | |
|---|---|
| `wmf_cube_swir50.cpp/.h` | kernel, top `wmf_cube_swir50` |
| `wmf_cube_swir50_tb.cpp` | csim testbench, pass/fail vs the Python int16 WMF on the same 50 bands |
| `prepare_wmf_cube_swir50_test_data.py` | test cubes (`--cols 16` csim, `4` cosim, `2` xsim), columns 600+ |
| `compare_scene_with_software.py` | C model on a whole scene vs the Python WMF |
| `vivado_sim/` | xsim RTL flow as in WMF_CUBE (testbench clock 5 ns). `run_sim.sh` takes the floating-point IP sim wrappers from `hls/sim` (generate them with `cosim.setup=true`, below); without them it falls back to WMF_CUBE's wrappers, which only works for a 10 ns build (it checks the `*_ip.tcl` configurations) |
| `../compare_wmf_cube_vs_swir50.py` | runs both C models on the whole scene and compares the score maps |

```bash
P=../../marsml-hyperspectral-main/.venv311/bin/python
$P prepare_wmf_cube_swir50_test_data.py --cols 16 --output wmf_cube_swir50_csim.bin
$P prepare_wmf_cube_swir50_test_data.py --cols 4  --output wmf_cube_swir50_cosim.bin
$P prepare_wmf_cube_swir50_test_data.py --cols 2  --output wmf_cube_swir50_vivado2.bin
source /tools/Xilinx/2025.2/Vitis/settings64.sh
vitis-run --mode hls --csim --config hls_config.cfg --work_dir WMF_CUBE_SWIR50
v++ -c    --mode hls        --config hls_config.cfg --work_dir WMF_CUBE_SWIR50
vitis-run --mode hls --impl --config $PWD/hls_config.cfg --work_dir WMF_CUBE_SWIR50   # ~25 min
# RTL sim files only (IP wrappers for the 200 MHz floating-point cores), no simulation:
cp hls_config.cfg cosim_setup.cfg && echo cosim.setup=true >> cosim_setup.cfg
vitis-run --mode hls --cosim --config cosim_setup.cfg --work_dir WMF_CUBE_SWIR50 && rm cosim_setup.cfg
cd vivado_sim && ./run_sim.sh            # output in run/run_sim.out
cd ../.. && $P compare_wmf_cube_vs_swir50.py   # -> comparison_wmf_cube_vs_swir50/
```

## ZCU104 results (current part)

Place & route and RTL simulation, reports in `results_zcu104_100MHz/` and `results_zcu104_200MHz/`. Comparison with
WMF_CUBE: `../COMPARISON.md`.

| | SWIR50 @ 100 MHz | SWIR50 @ 200 MHz |
|---|---|---|
| post-route period | 6.209 ns, met | **4.445 ns, met** (~225 MHz) |
| LUT / FF | 45,707 (20%) / 37,379 (8%) | 53,042 (23%) / 74,628 (16%) |
| DSP | 101 (6%) | 125 (7%) |
| BRAM (RAMB36 tiles) / URAM | 5 (1.6%) / 33 (34%) | 5 (1.6%) / 33 (34%) |
| power (vectorless estimate) | 1.435 W | 2.545 W |
| xsim: first column / column interval | 564,315 / 203,624 cycles | 620,392 / 221,625 cycles |
| full scene (1242 columns) | ~2.53 s | **~1.38 s** (1.84× faster) |
| xsim vs Python int16 (2 columns) | PASS, max\|d\| 4.5e-12 | PASS, max\|d\| 4.5e-12 |

## 200 MHz results on the xczu4cg (earlier part)

| | SWIR50 @ 100 MHz (`results_xczu4cg_100MHz/`) | SWIR50 @ 200 MHz |
|---|---|---|
| HLS estimated Fmax | – | 254 MHz (only retargeting the 100 MHz code: 46 MHz) |
| post-route period | 6.359 ns | **4.198 ns, timing met** (~238 MHz) |
| LUT | 45,532 (52%) | 52,999 (60%) |
| FF | 39,099 (22%) | 78,713 (45%) |
| DSP | 101 (14%) | 125 (17%) |
| BRAM (RAMB36 tiles) / URAM | 5 (3.9%) / 33 | 5 (3.9%) / 33 |
| xsim: first column done | 569,012 cycles | 659,691 cycles |
| xsim: column interval | 204,905 cycles = 2.05 ms | **231,866 cycles = 1.16 ms** |
| bottleneck stage | stage_covariance | stage_covariance (183 cycles/row; stage_score 169) |
| full scene (1242 columns) | ~2.55 s | **~1.44 s** (1.77× faster) |
| xsim vs Python int16 (2 columns) | PASS, max\|d\| 4.5e-12 | PASS, max\|d\| 4.5e-12 |
| csim (16 columns) | PASS | PASS, max\|d\| 4.5e-12 |

Cycle counts rise ~13% because the 200 MHz floating-point cores are deeper (dadd 5 → 12, dmul 6 → 10,
ddiv 22 → 59, dsqrt 30 → 57 cycles) and the per-row pipelines drain every row. FFs double for the same reason.
Remaining per-row overhead: covariance_rows spends 183 cycles on 50 + 68 cycles of work; flattening the row loops
would be the next speed-up.

## Comparison with WMF_CUBE on the xczu4cg (earlier part)

Same scene (`EMIT_L1B_RAD_001_20240217T052731_2404804_010`), same test columns (600+), xczu4cg-sfvc784-1-e, 10 ns.

### Correctness (each kernel against the Python int16 WMF on its own band set)

| | WMF_CUBE (188) | WMF_CUBE_SWIR50 (50) |
|---|---|---|
| csim, 16 columns, 18900 valid pixels | PASS, max\|d\| 8.4e-11 | PASS, max\|d\| 4.5e-12 |
| xsim RTL, 2 columns, 2260 valid pixels | PASS, max\|d\| 3.8e-11 | PASS, max\|d\| 4.5e-12, mean\|d\| 5.6e-13 |
| RTL vs Python float64 | max\|d\| 3.1e-3 | max\|d\| 2.9e-4 |

### Speed (xsim RTL, zero-latency memory model; SWIR50 columns are the 100 MHz build unless noted)

| | WMF_CUBE (188) | WMF_CUBE_SWIR50 (50) | ratio |
|---|---|---|---|
| first column done (pipeline fill) | 3,259,259 cycles | 569,012 cycles | 5.7× |
| column interval (steady state) | 1,208,613 cycles | **204,905 cycles** | **5.9×** |
| bottleneck stage | `stage_solve` (Cholesky, ~B³/6) | `stage_covariance` (~162 cycles/row) | |
| full scene, 1242 columns | ~1.50e9 cycles, **~15.0 s @ 100 MHz** | ~2.55e8 cycles, **~2.55 s @ 100 MHz** | 5.9× |
| full scene, SWIR50 at 200 MHz | | ~2.88e8 cycles, **~1.44 s @ 200 MHz** | **10.4×** |
| xsim wall time | 6 h 19 min | 1 h 11 min (shared CPU with implementation) | |

### Resources and timing (Vivado place & route, `vitis-run --impl`; SWIR50 at 100 MHz, see above for 200 MHz)

| | WMF_CUBE (188) | WMF_CUBE_SWIR50 (50) |
|---|---|---|
| LUT | 43,887 (50%) | 45,532 (52%) |
| FF | 37,391 (21%) | 39,099 (22%) |
| DSP | 105 (14%) | 101 (14%) |
| BRAM (RAMB36 tiles) | 25 (19.5%) | **5 (3.9%)** |
| URAM | 37 (77%) | 33 (69%) |
| post-route period | 7.344 ns (met) | **6.359 ns (met)** |

The logic does not shrink: the 32 MAC lanes, the float64 operators and the five AXI masters do not depend on the
band count. Only memories do. URAM stays high because the covariance accumulator is cyclic-partitioned into 32
banks, one URAM each, although a 50×50 accumulator uses a tiny fraction of them.

### Scores on the whole scene (`../compare_wmf_cube_vs_swir50.py`, C models, → `../comparison_wmf_cube_vs_swir50/`)

The two kernels are different filters (different bands whitened by a different covariance), so the maps are not
expected to be equal.

| | 188 bands | 50 bands |
|---|---|---|
| C model, whole scene (CPU) | 47.2 s | 4.7 s |
| background noise (robust σ) | 0.048 | 0.073 (1.54×) |
| mean of the 50 strongest pixels / σ | 15.0 | 14.8 |

- All 1.59 M valid pixels: Pearson r = 0.63, fit slope 0.97. Background noise dominates, and it differs between the
  filters.
- Strong signal agrees: pixels > 8σ r = 0.73, plume region (rows 860–960, columns 680–800) r = 0.82.
- The 50-band map is noisier and shows more surface-correlated structure (difference map), i.e. less clutter
  suppression than the wide 188-band filter, with similar detection strength on the main plume.
