"""Compare construction and peak RSS for retained views and native clone/take."""

import argparse
import resource
import sys
from time import perf_counter

import numpy as np

from data_cube import DataCube, Table, to_column


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("method", choices=["subcube", "clone"])
    parser.add_argument("--selection", choices=["range", "indexed"], default="range")
    parser.add_argument("--rows", type=int, default=500_000)
    parser.add_argument("--columns", type=int, default=8)
    parser.add_argument("--cubes", type=int, default=8)
    args = parser.parse_args()
    if args.rows < 4 or args.columns < 1 or args.cubes < 1:
        parser.error("need at least four rows, one metric, and one cube")

    table = Table()
    table.add_column("date", to_column(np.zeros(args.rows, dtype="datetime64[ns]")))
    table.add_column("key", to_column(np.arange(args.rows, dtype=np.int64)))
    values = [f"value_{i}" for i in range(args.columns)]
    for i, name in enumerate(values):
        table.add_column(name, to_column(np.arange(args.rows, dtype=np.float64) + i))
    cube = DataCube(table, keys=["key"], values=values).load()
    source = cube.cpp.data
    width = args.rows // 4
    if args.selection == "indexed":
        selections = [
            list(range(i % (args.rows - 2 * width), i % (args.rows - 2 * width) + 2 * width, 2))
            for i in range(args.cubes)
        ]
    else:
        selections = [
            range(i % (args.rows - width), i % (args.rows - width) + width)
            for i in range(args.cubes)
        ]

    rss_before = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss
    start = perf_counter()
    if args.method == "clone":
        children = [cube.cpp.clone(data=source.take(rows)) for rows in selections]
    elif args.selection == "range":
        children = [cube.cpp.subcube(rows.start, rows.stop) for rows in selections]
    else:
        children = [cube.cpp.subcube(rows) for rows in selections]
    elapsed = perf_counter() - start
    peak_rss = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss
    mib = 1024**2 if sys.platform == "darwin" else 1024
    print(
        f"{args.method} ({args.selection}): {len(children)} cubes x {children[0].shape[0]} rows, "
        f"{elapsed:.6f} s, peak RSS {peak_rss / mib:.1f} MiB "
        f"(before construction: {rss_before / mib:.1f} MiB)"
    )


if __name__ == "__main__":
    main()
