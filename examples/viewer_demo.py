"""A small, runnable example for the interactive cube viewer."""

import pandas

from data_cube import DataCube

cube = DataCube(
    pandas.DataFrame(
        {
            "date": [*pandas.date_range("2026-01-01", periods=4), pandas.Timestamp("2026-01-01")],
            "model": ["A", "A", "A", "A", "B"],
            "latency": [2, 6, 10, 30, 8],
        }
    ),
    keys=["model"],
    values=["latency"],
).load()

viewer = cube.viewer()
