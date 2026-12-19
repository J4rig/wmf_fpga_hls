// Testbench for wmf_cube_swir50: runs the whole test cube in one call and compares every pixel with the
// Python int16 WMF (pass/fail) and the Python float64 WMF (reported).
// Input: file produced by prepare_wmf_cube_swir50_test_data.py (argv[1], default wmf_cube_swir50_csim.bin).
// Output: wmf_cube_swir50_hls_scores.bin (float64[rows][cols]).

#include "wmf_cube_swir50.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <vector>

namespace {
constexpr double ABS_TOLERANCE = 1e-6;
constexpr double REL_TOLERANCE = 1e-4;

template <typename T>
bool read_vector(std::ifstream& input, std::vector<T>& data) {
    const std::streamsize size = static_cast<std::streamsize>(data.size() * sizeof(T));
    input.read(reinterpret_cast<char*>(data.data()), size);
    return input.gcount() == size;
}

bool open_test_data(std::ifstream& input, const char* name) {
    const std::string candidates[] = {
        name,
        std::string("../../../../") + name,
        std::string("../../../") + name,
    };
    for (const std::string& candidate : candidates) {
        input.clear();
        input.open(candidate, std::ios::binary);
        if (input.good()) {
            return true;
        }
    }
    return false;
}
}  // namespace

int main(int argc, char* argv[]) {
    const char* name = argc > 1 ? argv[1] : "wmf_cube_swir50_csim.bin";
    std::ifstream input;
    if (!open_test_data(input, name)) {
        std::cerr << "Could not open " << name << ". Generate it with prepare_wmf_cube_swir50_test_data.py.\n";
        return 1;
    }

    std::int32_t header[3];
    input.read(reinterpret_cast<char*>(header), sizeof(header));
    const int rows = header[0], cols = header[1], bands = header[2];
    if (!input || rows != WMF_ROWS || bands != WMF_BANDS || cols < 1) {
        std::cerr << "Unexpected cube shape " << rows << "x" << cols << "x" << bands << '\n';
        return 1;
    }

    std::vector<float> radiance(static_cast<size_t>(rows) * cols * bands);
    std::vector<double> target(bands);
    std::vector<double> expected_int16(static_cast<size_t>(rows) * cols);
    std::vector<double> expected_float64(static_cast<size_t>(rows) * cols);
    std::vector<double> actual(static_cast<size_t>(rows) * cols, 12345.0);
    if (!read_vector(input, radiance) || !read_vector(input, target) ||
        !read_vector(input, expected_int16) || !read_vector(input, expected_float64) ||
        input.peek() != std::ifstream::traits_type::eof()) {
        std::cerr << "Test data is truncated or has trailing bytes.\n";
        return 1;
    }

    // The four radiance ports are the same buffer, as on the board.
    wmf_cube_swir50(radiance.data(), radiance.data(), radiance.data(), radiance.data(),
             target.data(), actual.data(), cols);

    std::ofstream(std::string("wmf_cube_swir50_hls_scores.bin"), std::ios::binary)
        .write(reinterpret_cast<const char*>(actual.data()),
               static_cast<std::streamsize>(actual.size() * sizeof(double)));

    double max_vs_int16 = 0.0, sum_vs_int16 = 0.0, max_vs_float64 = 0.0, sum_vs_float64 = 0.0;
    int valid = 0, failed = 0, fill_mismatches = 0;
    for (size_t i = 0; i < actual.size(); ++i) {
        const bool expected_fill = expected_int16[i] == WMF_FILL_VALUE;
        const bool actual_fill = actual[i] == WMF_FILL_VALUE;
        if (expected_fill || actual_fill) {
            if (expected_fill != actual_fill) {
                ++fill_mismatches;
            }
            continue;
        }
        ++valid;
        const double d16 = std::abs(actual[i] - expected_int16[i]);
        const double d64 = std::abs(actual[i] - expected_float64[i]);
        max_vs_int16 = std::max(max_vs_int16, d16);
        sum_vs_int16 += d16;
        max_vs_float64 = std::max(max_vs_float64, d64);
        sum_vs_float64 += d64;
        if (!std::isfinite(actual[i]) ||
            d16 > ABS_TOLERANCE + REL_TOLERANCE * std::abs(expected_int16[i])) {
            ++failed;
        }
    }

    std::cout.setf(std::ios::scientific);
    std::cout.precision(3);
    const int total_failed = failed + fill_mismatches;
    std::cout << "cube " << rows << "x" << cols << "x" << bands << ", " << valid << " valid pixels\n"
              << "HLS vs SW int16   : max abs " << max_vs_int16
              << ", mean abs " << (valid ? sum_vs_int16 / valid : 0.0) << '\n'
              << "HLS vs SW float64 : max abs " << max_vs_float64
              << ", mean abs " << (valid ? sum_vs_float64 / valid : 0.0) << '\n'
              << "Fill mismatches: " << fill_mismatches << ", failed pixels: " << total_failed
              << (total_failed == 0 ? "  -> PASS" : "  -> FAIL") << '\n';
    return total_failed == 0 ? 0 : 1;
}
