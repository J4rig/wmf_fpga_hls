// Whole-cube wide matched filter (WMF) with an int16 covariance product, as a column dataflow pipeline,
// on the 50 EMIT bands in 2122-2488 nm. Same architecture and arithmetic as ../WMF_CUBE (188 bands);
// only the band count (wmf_cube_swir50.h) and the band-dependent FIFO depths / trip counts differ.
//
// Per column the arithmetic is the one of ../WMF_INT16 (and of the Python reference
// wmf_utils.AT_MF_select_window_alt(..., covariance_dtype=np.int16)):
//   mean, scale = 32767 / max|x - mean|, x_q = round_half_even((x - mean) * scale) as int16,
//   C = (x_q^T x_q) / scale^2 / (N - 1) with a 48-bit accumulator, Cholesky solve C w = mean * k,
//   score = (x - mean) . w / (mean * k) . w
//
// Five processes run concurrently, each on a different column (DATAFLOW), linked by FIFOs:
//
//   stage_mean  -> stage_amax -> stage_covariance -> stage_solve -> stage_score
//   (DDR read)     (DDR read)    (DDR read)                         (DDR read + write)
//
// stage_covariance's accumulator and stage_solve's factor matrix act as the ping-pong pair: the
// covariance of column c+1 is accumulated while column c is being solved.

#include "wmf_cube_swir50.h"

#include <ap_int.h>
#include <hls_stream.h>
#include <cmath>
#include <limits>

namespace {

typedef ap_int<16> q_t;
typedef ap_int<48> acc_t;

constexpr int TRIANGLE = WMF_BANDS * (WMF_BANDS + 1) / 2;  // packed lower triangle, 1275

// |sum| <= N * 32768^2 must fit in a signed 48-bit accumulator.
static_assert(WMF_BANDS < 256, "covariance_update uses 8-bit band counters");
static_assert((WMF_COV_LANES & (WMF_COV_LANES - 1)) == 0, "WMF_COV_LANES must be a power of two");
static_assert(static_cast<double>(WMF_ROWS) * 32768.0 * 32768.0 < 140737488355328.0,
              "48-bit accumulator could overflow");

// Number of (first, block) steps covering the lower triangle: sum_i (i / LANES + 1).
constexpr int covariance_steps() {
    int steps = 0;
    for (int first = 0; first < WMF_BANDS; ++first) {
        steps += first / WMF_COV_LANES + 1;
    }
    return steps;
}
constexpr int COV_STEPS = covariance_steps();

bool finite_value(double value) {
#pragma HLS INLINE
    return value == value &&
           value <= std::numeric_limits<double>::max() &&
           value >= -std::numeric_limits<double>::max();
}

ap_uint<64> double_bits(double value) {
#pragma HLS INLINE
    union { double d; std::uint64_t u; } converter;
    converter.d = value;
    return converter.u;
}

double bits_double(ap_uint<64> bits) {
#pragma HLS INLINE
    union { double d; std::uint64_t u; } converter;
    converter.u = bits.to_uint64();
    return converter.d;
}

// Round half to even (numpy.round) and saturate to int16.
q_t quantize(double value) {
#pragma HLS INLINE
    const double floor_value = std::floor(value);
    const double fraction = value - floor_value;
    long long rounded = static_cast<long long>(floor_value);
    if (fraction > 0.5 || (fraction == 0.5 && (rounded & 1))) {
        rounded += 1;
    }
    if (rounded > WMF_Q_MAX) rounded = WMF_Q_MAX;
    if (rounded < WMF_Q_MIN) rounded = WMF_Q_MIN;
    return static_cast<q_t>(rounded);
}

// Sum of WMF_PARTIAL_SUMS interleaved partial sums.
double reduce_partials(const double partial[WMF_PARTIAL_SUMS]) {
#pragma HLS INLINE
    double level[WMF_PARTIAL_SUMS];
#pragma HLS ARRAY_PARTITION variable=level type=complete
    for (int i = 0; i < WMF_PARTIAL_SUMS; ++i) {
#pragma HLS UNROLL
        level[i] = partial[i];
    }
    for (int width = WMF_PARTIAL_SUMS / 2; width >= 1; width /= 2) {
#pragma HLS UNROLL
        for (int i = 0; i < width; ++i) {
#pragma HLS UNROLL
            level[i] = level[i] + level[i + width];
        }
    }
    return level[0];
}

unsigned pixel_offset(int row, int column, int num_cols) {
#pragma HLS INLINE
    return (static_cast<unsigned>(row) * static_cast<unsigned>(num_cols) +
            static_cast<unsigned>(column)) * WMF_BANDS;
}

unsigned triangle_row_start(int row) {
#pragma HLS INLINE
    return static_cast<unsigned>(row) * static_cast<unsigned>(row + 1) / 2;
}

// ------------------------------------------------------------------------------------------------
// Stage 1: per-band mean and valid-pixel count of each column. Also forwards the target spectrum.
void stage_mean(const float* radiance, const double* target_spectrum, int num_cols,
                hls::stream<double>& spectrum_out,
                hls::stream<double>& mean_out, hls::stream<int>& count_out) {
spectrum:
    for (int band = 0; band < WMF_BANDS; ++band) {
#pragma HLS PIPELINE II=1
        spectrum_out.write(target_spectrum[band]);
    }

mean_columns:
    for (int column = 0; column < num_cols; ++column) {
#pragma HLS LOOP_TRIPCOUNT min=1 max=1242 avg=1242
        double sum[WMF_BANDS];
    clear:
        for (int band = 0; band < WMF_BANDS; ++band) {
#pragma HLS PIPELINE II=1
            sum[band] = 0.0;
        }
        int count = 0;
    mean_rows:
        for (int row = 0; row < WMF_ROWS; ++row) {
            const unsigned offset = pixel_offset(row, column, num_cols);
            bool valid = false;
        mean_bands:
            for (int band = 0; band < WMF_BANDS; ++band) {
#pragma HLS PIPELINE II=1
                const float value = radiance[offset + band];
                if (band == 0) {
                    valid = value != WMF_RADIANCE_FILL;
                }
                if (valid) {
                    sum[band] += static_cast<double>(value);
                }
            }
            count += valid ? 1 : 0;
        }
        const double divisor = count > 0 ? static_cast<double>(count) : 1.0;
    write_mean:
        for (int band = 0; band < WMF_BANDS; ++band) {
#pragma HLS PIPELINE II=1
            mean_out.write(sum[band] / divisor);
        }
        count_out.write(count);
    }
}

// ------------------------------------------------------------------------------------------------
// Stage 2: max |x - mean| over the column -> int16 scale.
void stage_amax(const float* radiance, int num_cols,
                hls::stream<double>& mean_in, hls::stream<int>& count_in,
                hls::stream<double>& mean_out, hls::stream<int>& count_out,
                hls::stream<double>& scale_out) {
amax_columns:
    for (int column = 0; column < num_cols; ++column) {
#pragma HLS LOOP_TRIPCOUNT min=1 max=1242 avg=1242
        double mean[WMF_BANDS];
        // Non-negative IEEE-754 doubles order like their bit patterns read as unsigned integers.
        ap_uint<64> band_max_bits[WMF_BANDS];
    forward:
        for (int band = 0; band < WMF_BANDS; ++band) {
#pragma HLS PIPELINE II=1
            const double value = mean_in.read();
            mean[band] = value;
            mean_out.write(value);
            band_max_bits[band] = 0;
        }
        count_out.write(count_in.read());

    amax_rows:
        for (int row = 0; row < WMF_ROWS; ++row) {
            const unsigned offset = pixel_offset(row, column, num_cols);
            bool valid = false;
        amax_bands:
            for (int band = 0; band < WMF_BANDS; ++band) {
#pragma HLS PIPELINE II=1
                const float value = radiance[offset + band];
                if (band == 0) {
                    valid = value != WMF_RADIANCE_FILL;
                }
                const ap_uint<64> magnitude_bits =
                    double_bits(std::fabs(static_cast<double>(value) - mean[band]));
                if (valid && magnitude_bits > band_max_bits[band]) {
                    band_max_bits[band] = magnitude_bits;
                }
            }
        }

        ap_uint<64> amax_bits = 0;
    amax_reduce:
        for (int band = 0; band < WMF_BANDS; ++band) {
#pragma HLS PIPELINE II=1
            if (band_max_bits[band] > amax_bits) {
                amax_bits = band_max_bits[band];
            }
        }
        double amax = bits_double(amax_bits);
        if (!(amax > 0.0)) {
            amax = 1.0;
        }
        scale_out.write(static_cast<double>(WMF_Q_MAX) / amax);
    }
}

// ------------------------------------------------------------------------------------------------
// Stage 3: int16 quantisation and int16 x int16 rank-1 updates into 48-bit accumulators,
// then the descaled covariance (packed lower triangle) is streamed to the solver.
void stage_covariance(const float* radiance, int num_cols,
                      hls::stream<double>& mean_in, hls::stream<int>& count_in,
                      hls::stream<double>& scale_in,
                      hls::stream<double>& mean_out, hls::stream<int>& count_out,
                      hls::stream<double>& covariance_out) {
    acc_t accumulator[WMF_BANDS][WMF_BANDS];
#pragma HLS ARRAY_PARTITION variable=accumulator type=cyclic factor=WMF_COV_LANES dim=2
#pragma HLS BIND_STORAGE variable=accumulator type=ram_2p impl=uram
    q_t quantized[WMF_BANDS];
#pragma HLS ARRAY_PARTITION variable=quantized type=cyclic factor=WMF_COV_LANES dim=1

init_accumulator:
    for (int first = 0; first < WMF_BANDS; ++first) {
        for (int block = 0; block < (WMF_BANDS + WMF_COV_LANES - 1) / WMF_COV_LANES; ++block) {
#pragma HLS PIPELINE II=1
            for (int lane = 0; lane < WMF_COV_LANES; ++lane) {
#pragma HLS UNROLL
                const int second = block * WMF_COV_LANES + lane;
                if (second < WMF_BANDS) {
                    accumulator[first][second] = 0;
                }
            }
        }
    }

covariance_columns:
    for (int column = 0; column < num_cols; ++column) {
#pragma HLS LOOP_TRIPCOUNT min=1 max=1242 avg=1242
        double mean[WMF_BANDS];
    forward:
        for (int band = 0; band < WMF_BANDS; ++band) {
#pragma HLS PIPELINE II=1
            const double value = mean_in.read();
            mean[band] = value;
            mean_out.write(value);
        }
        const int count = count_in.read();
        count_out.write(count);
        const double scale = scale_in.read();

    covariance_rows:
        for (int row = 0; row < WMF_ROWS; ++row) {
            const unsigned offset = pixel_offset(row, column, num_cols);
            bool valid = false;
        quantize_row:
            for (int band = 0; band < WMF_BANDS; ++band) {
#pragma HLS PIPELINE II=1
                const float value = radiance[offset + band];
                if (band == 0) {
                    valid = value != WMF_RADIANCE_FILL;
                }
                // Invalid rows contribute zeros, exactly like leaving them out.
                quantized[band] =
                    valid ? quantize((static_cast<double>(value) - mean[band]) * scale) : q_t(0);
            }

            // Lower triangle in blocks of WMF_COV_LANES, walked as one flat pipelined loop.
            // Unsigned 8-bit counters: first / WMF_COV_LANES is then a bit slice, which keeps the loop-carried
            // counter update short enough for 200 MHz.
            ap_uint<8> first = 0;
            ap_uint<8> block = 0;
        covariance_update:
            for (int step = 0; step < COV_STEPS; ++step) {
#pragma HLS PIPELINE II=1
#pragma HLS DEPENDENCE variable=accumulator type=inter false
                const q_t first_value = quantized[first];
                for (int lane = 0; lane < WMF_COV_LANES; ++lane) {
#pragma HLS UNROLL
                    const int second = block * WMF_COV_LANES + lane;
                    if (second <= first) {
                        const ap_int<32> product = first_value * quantized[second];
                        accumulator[first][second] += product;
                    }
                }
                if (block == first / WMF_COV_LANES) {
                    ++first;
                    block = 0;
                } else {
                    ++block;
                }
            }
        }

        // Descale, stream out, and clear the accumulator for the next column.
        const double scale_squared = scale * scale;
        const double normalizer = count > 1 ? static_cast<double>(count - 1) : 1.0;
        int first = 0;
        int second = 0;
    emit_covariance:
        for (int index = 0; index < TRIANGLE; ++index) {
#pragma HLS PIPELINE II=1
#pragma HLS DEPENDENCE variable=accumulator type=inter false
            const acc_t value = accumulator[first][second];
            accumulator[first][second] = 0;
            covariance_out.write(
                static_cast<double>(value.to_int64()) / scale_squared / normalizer);
            if (second == first) {
                ++first;
                second = 0;
            } else {
                ++second;
            }
        }
    }
}

// ------------------------------------------------------------------------------------------------
// Stage 4: Cholesky factorisation C = L L^T (in place, packed) and the two triangular solves.

void stage_solve(int num_cols,
                 hls::stream<double>& spectrum_in,
                 hls::stream<double>& mean_in, hls::stream<int>& count_in,
                 hls::stream<double>& covariance_in,
                 hls::stream<double>& mean_out, hls::stream<double>& weights_out,
                 hls::stream<double>& denominator_out, hls::stream<bool>& ok_out) {
    double spectrum[WMF_BANDS];
read_spectrum:
    for (int band = 0; band < WMF_BANDS; ++band) {
#pragma HLS PIPELINE II=1
        spectrum[band] = spectrum_in.read();
    }

    double factor[TRIANGLE];
#pragma HLS BIND_STORAGE variable=factor type=ram_2p impl=uram
    double target[WMF_BANDS];
    double inverse_diagonal[WMF_BANDS];
    double solution[WMF_BANDS];
    // Two copies of the current pivot column: one read port each in the trailing update.
    double column_i[WMF_BANDS];
    double column_k[WMF_BANDS];

solve_columns:
    for (int column = 0; column < num_cols; ++column) {
#pragma HLS LOOP_TRIPCOUNT min=1 max=1242 avg=1242
    forward:
        for (int band = 0; band < WMF_BANDS; ++band) {
#pragma HLS PIPELINE II=1
            const double value = mean_in.read();
            mean_out.write(value);
            target[band] = value * spectrum[band];
        }
        const int count = count_in.read();
    read_covariance:
        for (int index = 0; index < TRIANGLE; ++index) {
#pragma HLS PIPELINE II=1
            factor[index] = covariance_in.read();
        }

        bool ok = count >= 2;
        const double diagonal_scale = factor[0];
        if (!finite_value(diagonal_scale) || diagonal_scale <= 0.0) {
            ok = false;
        }

        // Right-looking Cholesky on the packed lower triangle: for each pivot j, take the square root,
        // scale column j, then apply the rank-1 trailing update A[i][k] -= L[i][j] * L[k][j] (j < k <= i)
        // as one flat loop. Every element is touched once per pivot, so that loop has no carried
        // dependency and runs at II=1 (~B^3/6 = 21k updates per column).
    cholesky_pivots:
        for (int j = 0; j < WMF_BANDS; ++j) {
            const unsigned pivot_index = triangle_row_start(j) + j;
            const double pivot_value = factor[pivot_index];
            if (!finite_value(pivot_value) || pivot_value <= diagonal_scale * 1e-14) {
                ok = false;
            }
            const double root = std::sqrt(pivot_value);
            const double inverse_root = 1.0 / root;
            factor[pivot_index] = root;
            inverse_diagonal[j] = inverse_root;

        scale_column:
            for (int i = j + 1; i < WMF_BANDS; ++i) {
#pragma HLS PIPELINE II=1
#pragma HLS LOOP_TRIPCOUNT min=0 max=49 avg=25
#pragma HLS DEPENDENCE variable=factor type=inter false
                const unsigned index = triangle_row_start(i) + j;
                const double value = factor[index] * inverse_root;
                factor[index] = value;
                column_i[i] = value;
                column_k[i] = value;
            }

            const int remaining = WMF_BANDS - 1 - j;
            const int update_steps = remaining * (remaining + 1) / 2;
            int i = j + 1;
            int k = j + 1;
            unsigned index = triangle_row_start(j + 1) + j + 1;
        trailing_update:
            for (int step = 0; step < update_steps; ++step) {
#pragma HLS PIPELINE II=1
#pragma HLS LOOP_TRIPCOUNT min=0 max=1225 avg=425
#pragma HLS DEPENDENCE variable=factor type=inter false
                factor[index] -= column_i[i] * column_k[k];
                if (k == i) {
                    ++i;
                    k = j + 1;
                    index = triangle_row_start(i) + j + 1;
                } else {
                    ++k;
                    ++index;
                }
            }
        }

        // Forward substitution: L y = target.
    forward_substitution:
        for (int row = 0; row < WMF_BANDS; ++row) {
            const unsigned row_start = triangle_row_start(row);
            double partial[WMF_PARTIAL_SUMS];
#pragma HLS ARRAY_PARTITION variable=partial type=complete
            for (int i = 0; i < WMF_PARTIAL_SUMS; ++i) {
#pragma HLS UNROLL
                partial[i] = 0.0;
            }
        forward_dot:
            for (int col = 0; col < row; ++col) {
#pragma HLS PIPELINE II=1
#pragma HLS LOOP_TRIPCOUNT min=0 max=49 avg=25
#pragma HLS DEPENDENCE variable=partial type=inter direction=RAW dependent=true distance=16
                partial[col % WMF_PARTIAL_SUMS] += factor[row_start + col] * solution[col];
            }
            solution[row] = (target[row] - reduce_partials(partial)) * inverse_diagonal[row];
        }

        // Back substitution: L^T w = y (in place in solution).
    back_substitution:
        for (int row = WMF_BANDS - 1; row >= 0; --row) {
            double partial[WMF_PARTIAL_SUMS];
#pragma HLS ARRAY_PARTITION variable=partial type=complete
            for (int i = 0; i < WMF_PARTIAL_SUMS; ++i) {
#pragma HLS UNROLL
                partial[i] = 0.0;
            }
        back_dot:
            for (int col = row + 1; col < WMF_BANDS; ++col) {
#pragma HLS PIPELINE II=1
#pragma HLS LOOP_TRIPCOUNT min=0 max=49 avg=25
#pragma HLS DEPENDENCE variable=partial type=inter direction=RAW dependent=true distance=16
                partial[col % WMF_PARTIAL_SUMS] +=
                    factor[triangle_row_start(col) + row] * solution[col];
            }
            solution[row] = (solution[row] - reduce_partials(partial)) * inverse_diagonal[row];
            if (!finite_value(solution[row])) {
                ok = false;
            }
        }

        double partial[WMF_PARTIAL_SUMS];
#pragma HLS ARRAY_PARTITION variable=partial type=complete
        for (int i = 0; i < WMF_PARTIAL_SUMS; ++i) {
#pragma HLS UNROLL
            partial[i] = 0.0;
        }
    denominator_dot:
        for (int band = 0; band < WMF_BANDS; ++band) {
#pragma HLS PIPELINE II=1
#pragma HLS DEPENDENCE variable=partial type=inter direction=RAW dependent=true distance=16
            partial[band % WMF_PARTIAL_SUMS] += target[band] * solution[band];
        }
        const double denominator = reduce_partials(partial);
        if (!finite_value(denominator) || denominator == 0.0) {
            ok = false;
        }

    write_weights:
        for (int band = 0; band < WMF_BANDS; ++band) {
#pragma HLS PIPELINE II=1
            weights_out.write(solution[band]);
        }
        denominator_out.write(denominator);
        ok_out.write(ok);
    }
}

// ------------------------------------------------------------------------------------------------
// Stage 5: score = (x - mean) . w / denominator for every pixel of the column.
void stage_score(const float* radiance, double* scores, int num_cols,
                 hls::stream<double>& mean_in, hls::stream<double>& weights_in,
                 hls::stream<double>& denominator_in, hls::stream<bool>& ok_in) {
score_columns:
    for (int column = 0; column < num_cols; ++column) {
#pragma HLS LOOP_TRIPCOUNT min=1 max=1242 avg=1242
        double mean[WMF_BANDS];
        double weights[WMF_BANDS];
    read_mean:
        for (int band = 0; band < WMF_BANDS; ++band) {
#pragma HLS PIPELINE II=1
            mean[band] = mean_in.read();
        }
    read_weights:
        for (int band = 0; band < WMF_BANDS; ++band) {
#pragma HLS PIPELINE II=1
            weights[band] = weights_in.read();
        }
        const double denominator = denominator_in.read();
        const bool ok = ok_in.read();
        // One divide per column; per row a multiply (a 59-cycle double divide per row at 200 MHz would make
        // this stage the pipeline bottleneck). Differs from score / denominator by <= ~1 ulp.
        const double inverse_denominator = 1.0 / denominator;

    score_rows:
        for (int row = 0; row < WMF_ROWS; ++row) {
#pragma HLS LOOP_FLATTEN off
            const unsigned offset = pixel_offset(row, column, num_cols);
            double partial[WMF_PARTIAL_SUMS];
#pragma HLS ARRAY_PARTITION variable=partial type=complete
            for (int i = 0; i < WMF_PARTIAL_SUMS; ++i) {
#pragma HLS UNROLL
                partial[i] = 0.0;
            }
            bool valid = false;
        score_bands:
            for (int band = 0; band < WMF_BANDS; ++band) {
#pragma HLS PIPELINE II=1
#pragma HLS DEPENDENCE variable=partial type=inter direction=RAW dependent=true distance=16
                const float value = radiance[offset + band];
                if (band == 0) {
                    valid = value != WMF_RADIANCE_FILL;
                }
                partial[band % WMF_PARTIAL_SUMS] +=
                    (static_cast<double>(value) - mean[band]) * weights[band];
            }
            double score = reduce_partials(partial) * inverse_denominator;
            if (!ok || !valid || !finite_value(score)) {
                score = WMF_FILL_VALUE;
            }
            scores[static_cast<unsigned>(row) * static_cast<unsigned>(num_cols) + column] = score;
        }
    }
}

}  // namespace

void wmf_cube_swir50(
    const float* radiance_mean,
    const float* radiance_amax,
    const float* radiance_cov,
    const float* radiance_score,
    const double* target_spectrum,
    double* scores,
    int num_cols) {
#pragma HLS INTERFACE m_axi port=radiance_mean offset=slave bundle=gmem0 depth=WMF_COSIM_RADIANCE_DEPTH max_read_burst_length=64
#pragma HLS INTERFACE m_axi port=target_spectrum offset=slave bundle=gmem0 depth=50
#pragma HLS INTERFACE m_axi port=radiance_amax offset=slave bundle=gmem1 depth=WMF_COSIM_RADIANCE_DEPTH max_read_burst_length=64
#pragma HLS INTERFACE m_axi port=radiance_cov offset=slave bundle=gmem2 depth=WMF_COSIM_RADIANCE_DEPTH max_read_burst_length=64
#pragma HLS INTERFACE m_axi port=radiance_score offset=slave bundle=gmem3 depth=WMF_COSIM_RADIANCE_DEPTH max_read_burst_length=64
#pragma HLS INTERFACE m_axi port=scores offset=slave bundle=gmem4 depth=WMF_COSIM_SCORES_DEPTH
#pragma HLS INTERFACE s_axilite port=radiance_mean bundle=control
#pragma HLS INTERFACE s_axilite port=radiance_amax bundle=control
#pragma HLS INTERFACE s_axilite port=radiance_cov bundle=control
#pragma HLS INTERFACE s_axilite port=radiance_score bundle=control
#pragma HLS INTERFACE s_axilite port=target_spectrum bundle=control
#pragma HLS INTERFACE s_axilite port=scores bundle=control
#pragma HLS INTERFACE s_axilite port=num_cols bundle=control
#pragma HLS INTERFACE s_axilite port=return bundle=control
#pragma HLS DATAFLOW

    hls::stream<double> spectrum("spectrum");
#pragma HLS STREAM variable=spectrum depth=50
    hls::stream<double> mean_1("mean_1"), mean_2("mean_2"), mean_3("mean_3"), mean_4("mean_4");
#pragma HLS STREAM variable=mean_1 depth=100
#pragma HLS STREAM variable=mean_2 depth=100
#pragma HLS STREAM variable=mean_3 depth=100
#pragma HLS STREAM variable=mean_4 depth=100
    hls::stream<int> count_1("count_1"), count_2("count_2"), count_3("count_3");
#pragma HLS STREAM variable=count_1 depth=2
#pragma HLS STREAM variable=count_2 depth=2
#pragma HLS STREAM variable=count_3 depth=2
    hls::stream<double> scale_2("scale_2");
#pragma HLS STREAM variable=scale_2 depth=2
    hls::stream<double> covariance("covariance");
#pragma HLS STREAM variable=covariance depth=64
    hls::stream<double> weights("weights");
#pragma HLS STREAM variable=weights depth=100
    hls::stream<double> denominator("denominator");
#pragma HLS STREAM variable=denominator depth=2
    hls::stream<bool> ok("ok");
#pragma HLS STREAM variable=ok depth=2

    stage_mean(radiance_mean, target_spectrum, num_cols, spectrum, mean_1, count_1);
    stage_amax(radiance_amax, num_cols, mean_1, count_1, mean_2, count_2, scale_2);
    stage_covariance(radiance_cov, num_cols, mean_2, count_2, scale_2, mean_3, count_3, covariance);
    stage_solve(num_cols, spectrum, mean_3, count_3, covariance, mean_4, weights, denominator, ok);
    stage_score(radiance_score, scores, num_cols, mean_4, weights, denominator, ok);
}
