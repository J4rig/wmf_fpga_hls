"""Compare the xsim RTL scores (scores_rtl.hex) with the Python references stored in the test cube."""

import argparse
from pathlib import Path

import numpy as np

from make_sim_data import read_cube

FILL = -9999.0


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cube", type=Path)
    parser.add_argument("--scores", type=Path, default=Path(__file__).resolve().parent / "run" / "scores_rtl.hex")
    args = parser.parse_args()

    rows, cols, _, _, _, expected_int16, expected_float64 = read_cube(args.cube)
    words = np.array([int(line, 16) for line in args.scores.read_text().split()], dtype=np.uint64)
    rtl = words.view(np.float64).reshape(rows, cols)

    ok = True
    print(f"cube {rows}x{cols}")
    for name, reference in [("RTL vs Python int16", expected_int16), ("RTL vs Python float64", expected_float64)]:
        fill_match = np.array_equal(rtl == FILL, reference == FILL)
        valid = (rtl != FILL) & (reference != FILL)
        d = np.abs(rtl[valid] - reference[valid])
        print(f"{name:<24} valid pixels {valid.sum()}, fill mask identical {fill_match}, "
              f"mean|d| {d.mean():.3e}, max|d| {d.max():.3e}")
        if reference is expected_int16:
            tolerance = 1e-6 + 1e-4 * np.abs(reference[valid])
            failed = int(np.sum(d > tolerance)) + int(np.sum(~np.isfinite(rtl[valid])))
            ok = fill_match and failed == 0
            print(f"{'':<24} failed pixels {failed}")
    for c in range(cols):
        v = rtl[:, c] != FILL
        print(f"  column {c}: {v.sum()} valid rows")
    print("PASS" if ok else "FAIL")
    raise SystemExit(0 if ok else 1)


if __name__ == "__main__":
    main()
