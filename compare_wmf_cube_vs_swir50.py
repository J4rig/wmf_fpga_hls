"""Run the WMF_CUBE (188 bands) and WMF_CUBE_SWIR50 (50 bands, 2122-2488 nm) HLS C models on a whole EMIT scene
and compare their score maps.

Both kernels are compiled with g++ against the Vitis HLS headers (the same C models that C simulation checks,
each verified there against the Python int16 WMF) and each is called once with the full cube of its band set.

    ../marsml-hyperspectral-main/.venv311/bin/python compare_wmf_cube_vs_swir50.py \
        [scene.nc] [--out-dir comparison_wmf_cube_vs_swir50]

Writes scores.npz, stats.json and comparison.png to --out-dir.
"""

import argparse
import ctypes
import json
import subprocess
import sys
import tempfile
import time
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
MARSML = HERE.parent / "marsml-hyperspectral-main"
sys.path.insert(0, str(MARSML))
from georeader.readers import emit  # noqa: E402
from data.matched_filter_utils.wmf import extended_bool_wavelengths, load_target_spectrum_mf  # noqa: E402

DEFAULT_SCENE = HERE.parent / "_intermediate_folder_" / "EMIT_L1B_RAD_001_20240217T052731_2404804_010.nc"
HLS_INCLUDE = "/tools/Xilinx/2025.2/Vitis/include"
ROWS, FILL = 1280, -9999.0
KERNELS = {
    "wmf_cube": dict(source=HERE / "WMF_CUBE" / "wmf_cube.cpp", bands=188, label="WMF_CUBE (188 bands)"),
    "wmf_cube_swir50": dict(source=HERE / "WMF_CUBE_SWIR50" / "wmf_cube_swir50.cpp", bands=50,
                            label="WMF_CUBE_SWIR50 (50 bands, 2122-2488 nm)"),
}


def band_indices(name: str, wavelengths: np.ndarray) -> np.ndarray:
    if name == "wmf_cube":
        return np.flatnonzero(extended_bool_wavelengths(wavelengths))
    return np.flatnonzero((wavelengths >= 2122.0) & (wavelengths <= 2488.0))


def build_kernel(name: str, source: Path, build_dir: Path):
    library = build_dir / f"lib{name}.so"
    subprocess.run(["g++", "-O2", "-std=c++14", "-shared", "-fPIC", "-w", f"-I{HLS_INCLUDE}",
                    str(source), "-o", str(library)], check=True)
    symbols = subprocess.run(["nm", "-D", "--defined-only", str(library)], check=True,
                             capture_output=True, text=True).stdout.splitlines()
    # The top function has C++ linkage: match its mangled name exactly (wmf_cube is a prefix of wmf_cube_swir50).
    symbol = next(line.split()[-1] for line in symbols if line.split()[-1].startswith(f"_Z{len(name)}{name}P"))
    function = getattr(ctypes.CDLL(str(library)), symbol)
    float_p, double_p = ctypes.POINTER(ctypes.c_float), ctypes.POINTER(ctypes.c_double)
    function.argtypes = [float_p, float_p, float_p, float_p, double_p, double_p, ctypes.c_int]
    function.restype = None
    return function


def run_kernel(name: str, image, wavelengths: np.ndarray, build_dir: Path):
    spec = KERNELS[name]
    indices = band_indices(name, wavelengths)
    assert len(indices) == spec["bands"], (name, len(indices))
    target = np.ascontiguousarray(
        load_target_spectrum_mf(wavelengths, image.mean_vza, image.mean_sza, image.fwhm)[indices], dtype=np.float64)
    cube = np.ascontiguousarray(image.read_from_bands(indices).load_raw(transpose=False), dtype=np.float32)
    assert cube.shape[0] == ROWS and cube.shape[2] == spec["bands"], cube.shape
    columns = cube.shape[1]
    kernel = build_kernel(name, spec["source"], build_dir)
    scores = np.empty((ROWS, columns), dtype=np.float64)
    rad = cube.ctypes.data_as(ctypes.POINTER(ctypes.c_float))
    t0 = time.time()
    kernel(rad, rad, rad, rad, target.ctypes.data_as(ctypes.POINTER(ctypes.c_double)),
           scores.ctypes.data_as(ctypes.POINTER(ctypes.c_double)), columns)
    elapsed = time.time() - t0
    wl = wavelengths[indices]
    print(f"{spec['label']}: bands {indices[0]}-{indices[-1]} ({wl[0]:.1f}-{wl[-1]:.1f} nm), "
          f"C model {elapsed:.1f} s")
    return scores, elapsed, [float(wl[0]), float(wl[-1])]


def describe(scores: np.ndarray) -> dict:
    v = scores[scores != FILL]
    p = np.percentile(v, [1, 50, 99, 99.9])
    return dict(valid=int(v.size), mean=float(v.mean()), std=float(v.std()),
                p1=float(p[0]), median=float(p[1]), p99=float(p[2]), p999=float(p[3]))


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("scene", type=Path, nargs="?", default=DEFAULT_SCENE)
    parser.add_argument("--out-dir", type=Path, default=HERE / "comparison_wmf_cube_vs_swir50")
    args = parser.parse_args()
    args.out_dir.mkdir(parents=True, exist_ok=True)

    image = emit.EMITImage(str(args.scene))
    wavelengths = np.asarray(image.wavelengths)
    results = {}
    with tempfile.TemporaryDirectory() as tmp:
        for name in KERNELS:
            results[name] = run_kernel(name, image, wavelengths, Path(tmp))

    a, b = results["wmf_cube"][0], results["wmf_cube_swir50"][0]
    both = (a != FILL) & (b != FILL)
    x, y = a[both], b[both]
    slope, intercept = np.polyfit(x, y, 1)
    # Agreement on the strongest detections: overlap of the top 0.1 % pixels of each map.
    k = max(1, int(round(0.001 * both.sum())))
    top_a = set(np.argpartition(-x, k)[:k].tolist())
    top_b = set(np.argpartition(-y, k)[:k].tolist())
    stats = dict(
        scene=args.scene.name,
        shape=list(a.shape),
        fill_mask_identical=bool(np.array_equal(a == FILL, b == FILL)),
        pixels_compared=int(both.sum()),
        pearson_r=float(np.corrcoef(x, y)[0, 1]),
        spearman_r=float(np.corrcoef(np.argsort(np.argsort(x)), np.argsort(np.argsort(y)))[0, 1]),
        linear_fit_swir50_vs_188=dict(slope=float(slope), intercept=float(intercept)),
        top_0p1_percent_overlap=len(top_a & top_b) / k,
        mean_abs_diff=float(np.abs(x - y).mean()),
        kernels={name: dict(label=KERNELS[name]["label"], bands=KERNELS[name]["bands"],
                            wavelength_nm=results[name][2], c_model_seconds=round(results[name][1], 2),
                            **describe(results[name][0])) for name in KERNELS},
    )
    np.savez_compressed(args.out_dir / "scores.npz", wmf_cube=a, wmf_cube_swir50=b)
    (args.out_dir / "stats.json").write_text(json.dumps(stats, indent=2))
    print(json.dumps(stats, indent=2))

    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    fig, axes = plt.subplots(1, 4, figsize=(20, 6.5), gridspec_kw=dict(width_ratios=[1, 1, 1, 1.2]))
    vmax = max(stats["kernels"][n]["p99"] for n in KERNELS)
    for ax, name, data in [(axes[0], "wmf_cube", a), (axes[1], "wmf_cube_swir50", b)]:
        im = ax.imshow(np.ma.masked_equal(data, FILL), cmap="viridis", vmin=0, vmax=vmax, interpolation="nearest")
        ax.set_title(KERNELS[name]["label"], fontsize=10)
        ax.set_xlabel("column")
        ax.set_ylabel("row")
        fig.colorbar(im, ax=ax, fraction=0.046, label="WMF score")
    diff = np.ma.masked_where(~both, b - a)
    lim = np.percentile(np.abs(diff.compressed()), 99)
    im = axes[2].imshow(diff, cmap="RdBu_r", vmin=-lim, vmax=lim, interpolation="nearest")
    axes[2].set_title("SWIR50 - 188 bands", fontsize=10)
    axes[2].set_xlabel("column")
    fig.colorbar(im, ax=axes[2], fraction=0.046)
    h = axes[3].hexbin(x, y, gridsize=200, bins="log", cmap="magma", mincnt=1)
    lo, hi = x.min(), x.max()
    axes[3].plot([lo, hi], [lo, hi], "--", color="0.5", lw=0.8, label="y = x")
    axes[3].plot([lo, hi], [slope * lo + intercept, slope * hi + intercept], "c-", lw=0.8,
                 label=f"fit: y = {slope:.3f}x + {intercept:.2e}")
    axes[3].set_xlabel("WMF_CUBE score (188 bands)")
    axes[3].set_ylabel("WMF_CUBE_SWIR50 score (50 bands)")
    axes[3].set_title(f"pixel scatter, r = {stats['pearson_r']:.3f}", fontsize=10)
    axes[3].legend(loc="upper left", fontsize=8)
    fig.colorbar(h, ax=axes[3], label="pixels (log)")
    fig.suptitle(f"{args.scene.name}: HLS C models on the whole scene", fontsize=11)
    fig.tight_layout()
    fig.savefig(args.out_dir / "comparison.png", dpi=130)
    print("wrote", args.out_dir)


if __name__ == "__main__":
    main()
