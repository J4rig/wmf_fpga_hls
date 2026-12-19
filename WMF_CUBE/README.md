# WMF_CUBE – whole-cube int16 wide matched filter as a column dataflow pipeline

One call processes a whole EMIT cube (1280 rows × `num_cols` columns × 188 WMF bands). Per column the arithmetic is
the int16-covariance WMF of `../WMF_INT16` / `wmf_utils.AT_MF_select_window_alt(..., covariance_dtype=np.int16)`.

```
            DDR                DDR               DDR                                        DDR (read + write)
             │                  │                 │                                          │
 stage_mean ──► stage_amax ──► stage_covariance ──► stage_solve ──────────────────────► stage_score
 mean, count    int16 scale     int16×int16 MACs     right-looking Cholesky +              (x-mean)·w / den
                                (32 lanes, 48-bit)   forward/back substitution
```

The five processes run concurrently on different columns (`#pragma HLS DATAFLOW`, FIFO channels). The covariance
accumulator (stage 3) and the factor matrix (stage 4) form the ping-pong pair.

## Interface

| argument | |
|---|---|
| `radiance_mean`, `radiance_amax`, `radiance_cov`, `radiance_score` | **the same buffer** (one AXI master per stage, bundles gmem0–gmem3): float32 `[1280][num_cols][188]`, i.e. EMIT `radiance[:, :, band_indices]` with `band_indices = extended_bool_wavelengths(...)` (bands 80–277 without the water gap). A pixel is invalid if its first band is -9999. |
| `target_spectrum` | float64 `[188]` (gmem0) |
| `scores` | float64 `[1280][num_cols]` (gmem4), -9999 where invalid |
| `num_cols` | number of columns (1242 for EMIT) |

## Files

| file | |
|---|---|
| `wmf_cube.cpp/.h` | kernel, top `wmf_cube` |
| `wmf_cube_tb.cpp` | testbench: whole test cube in one call, pass/fail vs the Python int16 WMF |
| `prepare_wmf_cube_test_data.py` | builds `wmf_cube_csim.bin` (16 columns) / `wmf_cube_cosim.bin` (4 columns) from the scene; local column 1 partly and column 2 fully invalid |
| `compare_scene_with_software.py` | compiles the kernel's C++ and runs it on a whole scene in one call vs the Python WMF |

```bash
P=../../marsml-hyperspectral-main/.venv311/bin/python
$P prepare_wmf_cube_test_data.py --cols 16 --output wmf_cube_csim.bin
$P prepare_wmf_cube_test_data.py --cols 4  --output wmf_cube_cosim.bin
source /tools/Xilinx/2025.2/Vitis/settings64.sh
vitis-run --mode hls --csim  --config hls_config.cfg --work_dir WMF_CUBE
v++ -c    --mode hls         --config hls_config.cfg --work_dir WMF_CUBE
vitis-run --mode hls --cosim --config hls_config.cfg --work_dir WMF_CUBE
```

The m_axi `depth` pragmas only size the co-simulation buffers (`WMF_COSIM_MAX_COLS` in `wmf_cube.h`); they do not
limit `num_cols` in hardware.

Note: the synthesis report uses the maximum trip count for every variable-length loop (Cholesky trailing update,
substitutions), so its latency for `stage_solve` is ~2.7× too high. Use the RTL simulation cycle count below.

## RTL simulation in Vivado xsim (`vivado_sim/`)

The Vitis `--cosim` flow does not finish for this design: it hung at 125 ns after 65 min using 12 GB of RAM.
Instead, `vivado_sim/` simulates the synthesised Verilog directly in Vivado xsim with a small SystemVerilog
testbench. The testbench drives AXI-Lite and has a zero-latency AXI4 memory model on gmem0–4.

| File | Purpose |
|---|---|
| `tb_wmf_cube.sv` | testbench: sets the pointers and `num_cols`, starts the kernel, waits for the interrupt, logs per-column finish cycles, dumps `scores_rtl.hex` |
| `axi_mem_slave.sv` | AXI4 burst memory slave on a shared byte array |
| `make_sim_data.py` | turns a cube `.bin` into `mem_init.hex` and `sim_params.svh` |
| `compare_sim.py` | RTL scores vs Python int16 and float64 references, PASS/FAIL |
| `run_sim.sh` | copies RTL from `hls/syn/verilog` and the FP IP, then runs xvlog/xvhdl, xelab, xsim and compare |

```bash
P=../../marsml-hyperspectral-main/.venv311/bin/python
$P prepare_wmf_cube_test_data.py --cols 2 --output wmf_cube_vivado2.bin
cd vivado_sim && ./run_sim.sh            # output in run/run_sim.out
```

Note: `$readmemh` of the ~2 MB image into a package array crashes the xsim 2025.2 kernel at start-up
("simulation engine not responding"), so the testbench loads memory with a `$fscanf` loop instead.

Result on the downloaded scene (columns 600–601; column 1 has rows 0–199 and 1000–1099 masked):

| | |
|---|---|
| RTL vs Python int16 | **PASS**: 2260 valid pixels, fill mask identical, mean\|d\| 5.8e-12, max\|d\| 3.8e-11 |
| RTL vs Python float64 | mean\|d\| 5.2e-4, max\|d\| 3.1e-3 (int16 quantisation, as in software) |
| first column done | 3,259,259 cycles (pipeline fill) |
| column interval (steady state) | **1,208,613 cycles**, 12.1 ms at 100 MHz |
| ap_done | 4,467,880 cycles |
| full scene estimate (1242 cols) | about 1.50e9 cycles, **~15.0 s at 100 MHz** |
| xsim wall time | 6 h 19 min (about 196 cycles/s; the double-precision solver dominates) |
