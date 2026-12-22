"""A small, runnable example for the interactive cube viewer."""

import pandas

from data_cube import DataCube

cube = DataCube(
    pandas.DataFrame(
        {
            "date": [*pandas.date_range("2026-01-01", periods=4), pandas.Timestamp("2026-01-01")]
            * 2,
            "model": ["A", "A", "A", "A", "B"] * 2,
            "device": ["cpu"] * 5 + ["gpu"] * 5,
            "latency": [2, 6, 10, 30, 8, 1, 3, 4, 12, 5],
            "memory": [100, 110, 120, 130, 90, 200, 210, 220, 230, 180],
        }
    ),
    keys=["model", "device"],
    values=["latency", "memory"],
).load()

viewer = cube.viewer()
