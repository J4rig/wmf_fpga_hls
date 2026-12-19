"""Run the wmf_cube_swir50 HLS C++ kernel on a whole EMIT scene (one call) and compare with the Python WMF.

wmf_cube_swir50.cpp is compiled with g++ against the Vitis HLS headers into a shared library and called once with
the full cube, i.e. the same C model that C simulation checks. References are the Python WMF with int16 and
float64 covariance (marsml-hyperspectral-main/data/matched_filter_utils), in sensor geometry.

    ../../marsml-hyperspectral-main/.venv311/bin/python compare_scene_with_software.py \
        ../../_intermediate_folder_/EMIT_L1B_RAD_001_20240217T052731_2404804_010.nc [--save out.npz]
"""

import argparse
import ctypes
import subprocess
import sys
import tempfile
import time
import warnings
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
MARSML = HERE.parents[1] / "marsml-hyperspectral-main"
sys.path.insert(0, str(MARSML))
from georeader.readers import emit  # noqa: E402
from data.matched_filter_utils.wmf import load_target_spectrum_mf  # noqa: E402
from data.matched_filter_utils.wmf_utils import AT_MF_select_window_alt  # noqa: E402
sys.path.insert(0, str(HERE))
from prepare_wmf_cube_swir50_test_data import swir_band_indices  # noqa: E402

ROWS, BANDS, FILL = 1280, 50, -9999.0
HLS_INCLUDE = "/tools/Xilinx/2025.2/Vitis/include"


def build_kernel(build_dir: Path):
    library = build_dir / "libwmf_cube_swir50.so"
    subprocess.run(["g++", "-O2", "-std=c++14", "-shared", "-fPIC", "-w", f"-I{HLS_INCLUDE}",
                    str(HERE / "wmf_cube_swir50.cpp"), "-o", str(library)], check=True)
    symbol = next(line.split()[-1] for line in
                  subprocess.run(["nm", "-D", "--defined-only", str(library)], check=True,
                                 capture_output=True, text=True).stdout.splitlines()
                  if "wmf_cube_swir50" in line)
    function = getattr(ctypes.CDLL(str(library)), symbol)
    float_p, double_p = ctypes.POINTER(ctypes.c_float), ctypes.POINTER(ctypes.c_double)
    function.argtypes = [float_p, float_p, float_p, float_p, double_p, double_p, ctypes.c_int]
    function.restype = None
    return function


def stats(name, ref, test):
    valid = (ref != FILL) & (test != FILL)
    d = np.abs(test[valid] - ref[valid])
    print(f"{name:<30} pixels={valid.sum():>8}  fill-mask identical={np.array_equal(ref == FILL, test == FILL)}  "
          f"mean|d|={d.mean():.3e}  max|d|={d.max():.3e}  r={np.corrcoef(ref[valid], test[valid])[0, 1]:.8f}")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("input_nc", type=Path)
    parser.add_argument("--save", type=Path, default=None, help="Optional .npz with the three WMF arrays")
    args = parser.parse_args()

    image = emit.EMITImage(str(args.input_nc))
    wavelengths = np.asarray(image.wavelengths)
    band_indices = swir_band_indices(wavelengths)
    target = load_target_spectrum_mf(wavelengths, image.mean_vza, image.mean_sza, image.fwhm)[band_indices]
    cube = np.ascontiguousarray(image.read_from_bands(band_indices).load_raw(transpose=False), dtype=np.float32)
    assert cube.shape[0] == ROWS and cube.shape[2] == BANDS, cube.shape
    columns = cube.shape[1]

    img = cube.astype(np.float64)
    img[img == FILL] = np.nan
    with warnings.catch_warnings():
        warnings.simplefilter("ignore")
        t0 = time.time()
        sw_int16 = np.nan_to_num(AT_MF_select_window_alt(img, target, covariance_dtype=np.int16), nan=FILL)
        t_sw16 = time.time() - t0
        sw_float64 = np.nan_to_num(AT_MF_select_window_alt(img, target), nan=FILL)
    del img

    with tempfile.TemporaryDirectory() as tmp:
        kernel = build_kernel(Path(tmp))
        target_c = np.ascontiguousarray(target, dtype=np.float64)
        hls = np.empty((ROWS, columns), dtype=np.float64)
        rad = cube.ctypes.data_as(ctypes.POINTER(ctypes.c_float))
        t0 = time.time()
        kernel(rad, rad, rad, rad, target_c.ctypes.data_as(ctypes.POINTER(ctypes.c_double)),
               hls.ctypes.data_as(ctypes.POINTER(ctypes.c_double)), columns)
        t_hls = time.time() - t0

    print(f"scene {args.input_nc.name}: {ROWS} x {columns} pixels, {BANDS} bands, one wmf_cube_swir50 call")
    print(f"CPU runtime: Python int16 WMF {t_sw16:.1f} s, wmf_cube_swir50 C model {t_hls:.1f} s")
    stats("HLS cube  vs  SW int16", sw_int16, hls)
    stats("HLS cube  vs  SW float64", sw_float64, hls)
    stats("SW int16  vs  SW float64", sw_float64, sw_int16)
    if args.save:
        np.savez_compressed(args.save, hls_cube=hls, sw_int16=sw_int16, sw_float64=sw_float64)
        print("saved", args.save)


if __name__ == "__main__":
    main()
