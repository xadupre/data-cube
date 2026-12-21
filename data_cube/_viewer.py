"""Export an interactive snapshot whose reductions are computed by data-cube."""

import html
import json
import math
import re
from pathlib import Path
from typing import TYPE_CHECKING, Sequence

from ._convert import _scalar_to_python
from .cube_py._cubepy import ColumnType, Duration, Timestamp
from .data_cube import CubeViewDef

if TYPE_CHECKING:
    from .data_cube import DataCube

_ASSETS = Path(__file__).with_name("_viewer_assets")
_REDUCERS = ("min", "max", "mean", "median")


def _cell(value):
    if isinstance(value, (Timestamp, Duration)):
        return "temporal", _scalar_to_python(value).isoformat()
    if isinstance(value, int) and not -(2**53) < value < 2**53:
        return "integer", str(value)
    if isinstance(value, float) and not math.isfinite(value):
        return None if math.isnan(value) else ("infinity", str(value))
    return value


def _cells(column):
    return [_cell(value) for value in column.to_list()]


def _exact(name):
    return "^" + re.escape(name) + "$"


def _snapshot(cube, values):
    dims = cube.keys_time
    table = cube.cpp.data
    measures = {
        name: block
        for name in cube.values
        if (
            (block := table.column(name)).is_numeric
            and block.type not in (ColumnType.COMPLEX64, ColumnType.COMPLEX128)
        )
        or block.type in (ColumnType.DateTime, ColumnType.Duration)
    }
    if isinstance(values, str):
        raise TypeError("Pass measure names as a sequence, not a string.")
    names = list(measures if values is None else values)
    if not names or len(set(names)) != len(names) or any(name not in measures for name in names):
        raise ValueError(
            f"Select distinct numeric or temporal cube measures from {list(measures)}."
        )

    raw = zip(
        *[_cells(table.column(name)) for name in dims],
        *[_cells(measures[name]) for name in names],
    )
    index = [_exact(name) for name in dims]
    reductions = []
    for reduced in dims:
        remaining = [name for name in dims if name != reduced]
        operations = {}
        for operation in _REDUCERS:
            groups = {}
            for i, measure in enumerate(names if table.num_rows else []):
                definition = CubeViewDef(
                    index,
                    [_exact(measure)],
                    key_agg=[_exact(reduced)],
                    agg_args=operation,
                    ignore_unique=False,
                    dropna=False,
                )
                frame = cube.cpp.view(definition.to_cpp(cube.values))
                axes = dict(zip(frame.index_names[:-1], frame.index[:-1]))
                for *keys, value in zip(
                    *[_cells(axes[name]) for name in remaining], _cells(frame.data[0])
                ):
                    group = groups.setdefault(tuple(keys), [None] * len(names))
                    group[i] = value
            operations[operation] = [[*key, *group] for key, group in groups.items()]
        reductions.append(operations)

    return {
        "version": 1,
        "dimensions": dims,
        "measures": names,
        "rows": list(raw),
        "reductions": reductions,
    }


def _iframe(snapshot_json):
    data = snapshot_json.replace("<", r"\u003c")
    style = (_ASSETS / "viewer.css").read_text(encoding="utf-8")
    script = (_ASSETS / "viewer.js").read_text(encoding="utf-8")
    document = f"""<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta http-equiv="Content-Security-Policy"
 content="default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'">
<title>Data cube</title><style>{style}</style></head>
<body><main id="viewer"></main><script type="application/json" id="snapshot">{data}</script>
<script>{script}</script></body></html>"""
    return (
        '<iframe title="Interactive data cube" sandbox="allow-scripts" '
        f'style="width:100%;height:34rem;border:0" srcdoc="{html.escape(document)}"></iframe>'
    )


class CubeViewer:
    """A portable snapshot of a loaded cube, with one optional reduced dimension at a time."""

    def __init__(self, cube: "DataCube", values: Sequence[str] | None = None):
        self._json = json.dumps(_snapshot(cube, values), ensure_ascii=True, separators=(",", ":"))

    def to_json(self) -> str:
        """Return the snapshot JSON, suitable for a ``.cube.json`` file."""
        return self._json

    def to_html(self) -> str:
        """Return a self-contained HTML fragment containing the interactive viewer."""
        return _iframe(self._json)

    def _repr_html_(self) -> str:
        return self.to_html()
