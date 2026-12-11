"""Compare scalar column reductions in data-cube, pandas, NumPy and Polars."""

import argparse
import platform
import timeit
from functools import partial
from statistics import median

import numpy as np
import pandas as pd

from data_cube import __version__ as cube_version
from data_cube import to_column

DTYPES = ("float16", "float32", "float64")
SELECTIONS = ("median", "min", "max")
WIDENED = ("sum", "mean", "var", "std")
OPERATIONS = (
    "sum",
    "mean",
    *SELECTIONS,
    "var",
    "std",
    "count",
    "size",
    "nunique",
    "first",
    "last",
)


def numpy_first(values: np.ndarray):
    return values[np.argmax(~np.isnan(values))]


def polars_reductions(values: np.ndarray, stats_values: np.ndarray):
    import polars as pl

    polars_values = values if hasattr(pl, "Float16") else stats_values
    column = pl.Series("value", polars_values, nan_to_null=True)
    stats = (
        column
        if stats_values is polars_values
        else pl.Series("value", stats_values, nan_to_null=True)
    )
    return {
        **{name: getattr(column, name) for name in (*SELECTIONS, "count")},
        "sum": stats.sum,
        "mean": stats.mean,
        "var": partial(stats.var, ddof=1),
        "std": partial(stats.std, ddof=1),
        "size": partial(len, column),
        "nunique": lambda: column.drop_nulls().n_unique(),
        "first": lambda: column.drop_nulls().first(),
        "last": lambda: column.drop_nulls().last(),
    }


def reduction_calls(values: np.ndarray, include_polars: bool):
    column = to_column(values)
    stats_values = values.astype(np.float32) if values.dtype == np.float16 else values
    pandas_col = pd.Series(values)
    pandas_stats = pandas_col if stats_values is values else pd.Series(stats_values)
    reductions = {
        "data-cube": {name: partial(column.reduce, name) for name in OPERATIONS},
        "pandas": {
            **{name: getattr(pandas_col, name) for name in (*SELECTIONS, "count", "nunique")},
            "sum": pandas_stats.sum,
            "mean": pandas_stats.mean,
            "var": partial(pandas_stats.var, ddof=1),
            "std": partial(pandas_stats.std, ddof=1),
            "size": partial(len, pandas_col),
            "first": lambda: pandas_col.iat[pandas_col.first_valid_index()],
            "last": lambda: pandas_col.iat[pandas_col.last_valid_index()],
        },
        "NumPy": {
            **{name: partial(getattr(np, f"nan{name}"), values) for name in SELECTIONS},
            "sum": partial(np.nansum, stats_values),
            "mean": partial(np.nanmean, stats_values),
            "var": partial(np.nanvar, stats_values, ddof=1),
            "std": partial(np.nanstd, stats_values, ddof=1),
            "count": lambda: np.count_nonzero(~np.isnan(values)),
            "size": partial(len, values),
            "nunique": lambda: np.unique(values[~np.isnan(values)]).size,
            "first": partial(numpy_first, values),
            "last": partial(numpy_first, values[::-1]),
        },
    }
    if include_polars:
        reductions["Polars"] = polars_reductions(values, stats_values)
    return reductions


def benchmark(
    rows: int,
    dtype: str,
    missing: bool,
    repeat: int,
    number: int,
    *,
    operations: tuple[str, ...] = OPERATIONS,
    include_polars: bool = True,
) -> pd.DataFrame:
    """Check each reduction against NumPy and return median microseconds per call."""
    values = (np.arange(rows) % 1009).astype(dtype) / 16
    if missing:
        values[::23] = np.nan
        values[-1] = np.nan

    reductions = reduction_calls(values, include_polars)
    case = f"{rows:,} rows, {dtype}, {'with NaNs' if missing else 'no NaNs'}"
    timings = {}
    for operation in operations:
        expected = reductions["NumPy"][operation]()
        for backend, calls in reductions.items():
            if backend == "NumPy":
                continue
            actual = calls[operation]()
            context = f"{backend} {operation} ({case}) disagrees with NumPy"
            if operation in WIDENED:
                rtol = 1e-12 if dtype == "float64" else 5e-6
                np.testing.assert_allclose(actual, expected, rtol=rtol, atol=0, err_msg=context)
            else:
                np.testing.assert_equal(actual, expected, err_msg=context)

        timings[operation] = {
            backend: median(timeit.repeat(calls[operation], repeat=repeat, number=number))
            * 1e6
            / number
            for backend, calls in reductions.items()
        }
    return pd.DataFrame.from_dict(timings, orient="index").rename_axis("reduction")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rows", type=int, nargs="+", default=[1_000, 100_000])
    parser.add_argument("--dtype", choices=DTYPES, nargs="+", default=DTYPES)
    parser.add_argument("--repeat", type=int, default=7, help="number of timing samples")
    parser.add_argument("--number", type=int, default=5, help="calls per timing sample")
    args = parser.parse_args()
    if min(args.rows) < 4:
        parser.error("--rows must be at least 4 to leave two valid values in the NaN case")
    if args.repeat < 1 or args.number < 1:
        parser.error("--repeat and --number must be positive")

    import polars as pl

    print(
        f"Python {platform.python_version()} ({platform.machine()}), "
        f"data-cube {cube_version}, pandas {pd.__version__}, NumPy {np.__version__}, "
        f"Polars {pl.__version__} ({pl.thread_pool_size()} threads)"
    )
    print(f"Median time per call (us), {args.repeat} samples of {args.number} calls")
    if "float16" in args.dtype:
        print(f"float16: pandas, NumPy and Polars use float32 for {', '.join(WIDENED)}.")
        if not hasattr(pl, "Float16"):
            print("This Polars version uses float32 for all float16 cases.")
    for rows in args.rows:
        for dtype in args.dtype:
            for missing in (False, True):
                timings = benchmark(rows, dtype, missing, args.repeat, args.number)
                print(f"\n{rows:,} rows, {dtype}, {'with NaNs' if missing else 'no NaNs'}")
                print(timings.to_string(float_format=lambda elapsed: f"{elapsed:.3f}"))


if __name__ == "__main__":
    main()
