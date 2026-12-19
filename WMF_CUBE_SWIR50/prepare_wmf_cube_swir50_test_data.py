"""Build a test cube for the wmf_cube_swir50 testbench from a real EMIT scene.

Takes `--cols` consecutive columns starting at `--start` (all 1280 rows, the 50 EMIT bands in 2122-2488 nm) and, if the cube
has at least 2 columns, makes local column 1 partially invalid (rows 0-199 and 1000-1099 set to the fill value)
and, with at least 3 columns, local column 2 entirely invalid. References are the Python WMF with int16 and float64 covariance
(marsml-hyperspectral-main/data/matched_filter_utils), computed on exactly this cube.

Output format (little endian):
    int32 rows, cols, bands
    float32 radiance[rows][cols][bands]
    float64 target_spectrum[bands]
    float64 expected_int16[rows][cols]
    float64 expected_float64[rows][cols]

    ../../marsml-hyperspectral-main/.venv311/bin/python prepare_wmf_cube_swir50_test_data.py --cols 16 --output wmf_cube_swir50_csim.bin
    ../../marsml-hyperspectral-main/.venv311/bin/python prepare_wmf_cube_swir50_test_data.py --cols 4  --output wmf_cube_swir50_cosim.bin
"""

import argparse
import sys
import warnings
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
MARSML = HERE.parents[1] / "marsml-hyperspectral-main"
sys.path.insert(0, str(MARSML))
from georeader.readers import emit  # noqa: E402
from data.matched_filter_utils.wmf import load_target_spectrum_mf  # noqa: E402
from data.matched_filter_utils.wmf_utils import AT_MF_select_window_alt  # noqa: E402

DEFAULT_SCENE = HERE.parents[1] / "_intermediate_folder_" / "EMIT_L1B_RAD_001_20240217T052731_2404804_010.nc"
FILL = -9999.0
WAVELENGTH_RANGE_NM = (2122.0, 2488.0)  # 50 EMIT bands, indices 234-283
BANDS = 50


def swir_band_indices(wavelengths: np.ndarray) -> np.ndarray:
    indices = np.flatnonzero((wavelengths >= WAVELENGTH_RANGE_NM[0]) & (wavelengths <= WAVELENGTH_RANGE_NM[1]))
    assert len(indices) == BANDS, f"expected {BANDS} bands in {WAVELENGTH_RANGE_NM} nm, got {len(indices)}"
    return indices


def load_scene_block(scene: Path, start: int, cols: int):
    image = emit.EMITImage(str(scene))
    wavelengths = np.asarray(image.wavelengths)
    band_indices = swir_band_indices(wavelengths)
    target = load_target_spectrum_mf(wavelengths, image.mean_vza, image.mean_sza, image.fwhm)[band_indices]
    radiance = image.nc_ds.variables["radiance"]
    block = np.asarray(radiance[:, start:start + cols, :], dtype=np.float32)[:, :, band_indices]
    image.nc_ds.close()
    return np.ascontiguousarray(block), np.asarray(target, dtype=np.float64)


def python_wmf(cube: np.ndarray, target: np.ndarray, covariance_dtype) -> np.ndarray:
    img = cube.astype(np.float64)
    img[img == FILL] = np.nan
    with warnings.catch_warnings():
        warnings.simplefilter("ignore")
        scores = AT_MF_select_window_alt(img, target, covariance_dtype=covariance_dtype)
    return np.nan_to_num(scores, nan=FILL)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--scene", type=Path, default=DEFAULT_SCENE)
    parser.add_argument("--start", type=int, default=600)
    parser.add_argument("--cols", type=int, default=16)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()

    cube, target = load_scene_block(args.scene, args.start, args.cols)
    if args.cols >= 2:
        cube[0:200, 1, :] = FILL
        cube[1000:1100, 1, :] = FILL
    if args.cols >= 3:
        cube[:, 2, :] = FILL

    expected_int16 = python_wmf(cube, target, np.int16)
    expected_float64 = python_wmf(cube, target, np.float64)

    rows, cols, bands = cube.shape
    with args.output.open("wb") as out:
        np.array([rows, cols, bands], dtype="<i4").tofile(out)
        cube.astype("<f4").tofile(out)
        target.astype("<f8").tofile(out)
        expected_int16.astype("<f8").tofile(out)
        expected_float64.astype("<f8").tofile(out)
    valid = expected_int16 != FILL
    print(f"{args.output.name}: cube {rows}x{cols}x{bands} from column {args.start}, "
          f"{valid.sum()} valid pixels, fill columns {np.flatnonzero(~valid.any(axis=0)).tolist()}, "
          f"max|int16 - float64| = {np.abs(expected_int16 - expected_float64)[valid].max():.3e}")


if __name__ == "__main__":
    main()
