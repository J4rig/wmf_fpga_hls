#ifndef WMF_CUBE_SWIR50_H
#define WMF_CUBE_SWIR50_H

#include <cstdint>

// Rows (along-track lines) and bands per scene. Columns are a runtime argument.
// The 50 bands are the EMIT bands with 2122 nm <= wavelength <= 2488 nm (EMIT band indices 234-283,
// 2123.0-2485.5 nm), i.e. the SWIR methane window, instead of the 188 extended-WMF bands of ../WMF_CUBE.
constexpr int WMF_ROWS = 1280;
constexpr int WMF_BANDS = 50;
constexpr double WMF_WAVELENGTH_MIN_NM = 2122.0;
constexpr double WMF_WAVELENGTH_MAX_NM = 2488.0;
constexpr double WMF_FILL_VALUE = -9999.0;
constexpr float WMF_RADIANCE_FILL = -9999.0f;

// int16 quantisation range, same as covariance_dtype.ipynb / wmf_utils.compute_covariance.
constexpr int WMF_Q_MAX = 32767;
constexpr int WMF_Q_MIN = -32768;

// Parallel int16 multiply-accumulate lanes in the covariance stage.
constexpr int WMF_COV_LANES = 32;
// Interleaved partial sums used to pipeline double-precision dot products at II=1
// (must be >= the latency of a double add at the target clock: 12 cycles at 5 ns / 200 MHz, 5 cycles at 10 ns).
// The DEPENDENCE distance=16 pragmas in wmf_cube_swir50.cpp must equal this value.
constexpr int WMF_PARTIAL_SUMS = 16;

// Largest cube the C/RTL co-simulation testbench uses (only sizes the m_axi depth pragmas).
#define WMF_COSIM_MAX_COLS 4
#define WMF_COSIM_RADIANCE_DEPTH (1280 * WMF_COSIM_MAX_COLS * 50)
#define WMF_COSIM_SCORES_DEPTH (1280 * WMF_COSIM_MAX_COLS)

// Wide matched filter with int16 covariance for a whole EMIT cube, 50 SWIR bands (2122-2488 nm).
//
// radiance_*      : the same buffer passed four times (one AXI master per pipeline stage), float32,
//                   layout [WMF_ROWS][num_cols][WMF_BANDS] (= EMIT radiance restricted to the 50 bands in 2122-2488 nm,
//                   as returned by EMITImage.read_from_bands(...).load_raw(transpose=False)).
//                   A pixel is invalid when its first band equals WMF_RADIANCE_FILL.
// target_spectrum : [WMF_BANDS] methane target spectrum k.
// scores          : [WMF_ROWS][num_cols] WMF output, WMF_FILL_VALUE where invalid.
void wmf_cube_swir50(
    const float* radiance_mean,
    const float* radiance_amax,
    const float* radiance_cov,
    const float* radiance_score,
    const double* target_spectrum,
    double* scores,
    int num_cols);

#endif
