import json
from pathlib import Path

import pandas
import pytest

from data_cube import DataCube


def demo_cube():
    return DataCube(
        pandas.DataFrame(
            {
                "date": [
                    *pandas.date_range("2026-01-01", periods=4),
                    pandas.Timestamp("2026-01-01"),
                ]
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


def test_viewer_native_reductions_and_demo():
    snapshot = json.loads(demo_cube().viewer().to_json())
    demo = Path(__file__).resolve().parents[2] / "docs" / "viewer-demo.cube.json"
    if demo.is_file():
        assert snapshot == json.loads(demo.read_text(encoding="utf-8"))
    assert snapshot["dimensions"] == ["date", "device", "model"]
    assert snapshot["reductions"][0] == {
        "min": [
            ["cpu", "A", 2, 100],
            ["gpu", "A", 1, 200],
            ["cpu", "B", 8, 90],
            ["gpu", "B", 5, 180],
        ],
        "max": [
            ["cpu", "A", 30, 130],
            ["gpu", "A", 12, 230],
            ["cpu", "B", 8, 90],
            ["gpu", "B", 5, 180],
        ],
        "mean": [
            ["cpu", "A", 12, 115],
            ["gpu", "A", 5, 215],
            ["cpu", "B", 8, 90],
            ["gpu", "B", 5, 180],
        ],
        "median": [
            ["cpu", "A", 8, 115],
            ["gpu", "A", 3.5, 215],
            ["cpu", "B", 8, 90],
            ["gpu", "B", 5, 180],
        ],
    }


def test_viewer_preserves_coordinates_missing_values_and_selected_measure_order():
    data = pandas.DataFrame(
        {
            "date": pandas.to_datetime(["2026-01-01", "2026-01-02", "2026-01-01"]),
            "model": ["m", "m", None],
            "opt.level": [1, 1, 1],
            "large": [2**53 + 1, 2**53 + 3, 10],
            "latency": [2.0, 6.0, None],
            "note": ["x", "y", "z"],
        }
    )
    cube = DataCube(data, keys=["model", "^opt[.]level$"], values=["large", "latency", "note"])
    cube.load()
    snapshot = json.loads(cube.viewer(values=["latency", "large"]).to_json())
    assert snapshot["measures"] == ["latency", "large"]
    assert snapshot["rows"][0][3:] == [2.0, ["integer", str(2**53 + 1)]]
    assert snapshot["reductions"][0]["max"] == [
        ["m", 1, 6.0, ["integer", str(2**53 + 3)]],
        [None, 1, None, 10],
    ]
    with pytest.raises(ValueError, match="numeric or temporal"):
        cube.viewer(values=["note"])


def test_viewer_empty_cube():
    data = pandas.DataFrame(
        {"date": pandas.Series(dtype="datetime64[ns]"), "model": [], "latency": []}
    )
    cube = DataCube(data, keys=["model"], values=["latency"]).load()
    snapshot = json.loads(cube.viewer().to_json())
    assert snapshot["rows"] == snapshot["reductions"][0]["mean"] == []
