"""
Conversions between pandas objects and the C++ structures
(:class:`ColumnBlock`, :class:`Table`, :class:`Frame`).
"""

import datetime
from typing import Any, Dict, List, Sequence
import numpy as np
import pandas
from .cube_py._cubepy import ColumnBlock, ColumnType, Duration, Frame, Table, Timestamp

_TIMESTAMPS = (Timestamp, datetime.date, np.datetime64)
_DURATIONS = (Duration, datetime.timedelta, np.timedelta64)


def _is_missing(value: Any) -> bool:
    if value is None:
        return True
    try:
        res = pandas.isna(value)
    except (TypeError, ValueError):
        return False
    return bool(res) if isinstance(res, (bool, np.bool_)) else False


def to_value(value: Any) -> Any:
    """
    Converts a python value into a value the C++ code understands
    (None, int, float, str, :class:`Timestamp` or :class:`Duration`).
    """
    if isinstance(value, (Timestamp, Duration)):
        return value
    if _is_missing(value):
        return None
    # NumPy timedelta scalars also satisfy isinstance(value, np.integer).
    if isinstance(value, _DURATIONS):
        return Duration(int(pandas.Timedelta(value).as_unit("ns").value))
    if isinstance(value, (bool, np.bool_)):
        return int(value)
    if isinstance(value, (int, np.integer)):
        return int(value)
    if isinstance(value, (float, np.floating)):
        return float(value)
    if isinstance(value, str):
        return value
    if isinstance(value, _TIMESTAMPS):
        ts = pandas.Timestamp(value)
        if ts.tzinfo is not None:
            ts = ts.tz_convert("UTC").tz_localize(None)
        return Timestamp(int(ts.as_unit("ns").value))
    return str(value)


def _object_to_column(arr: np.ndarray) -> ColumnBlock:
    missing = np.asarray(pandas.isna(arr), dtype=bool)
    present = arr[~missing]
    if present.size == 0:
        return ColumnBlock.from_float64(np.full(arr.shape[0], np.nan, dtype=np.float64))
    for types, factory in (
        (_TIMESTAMPS, ColumnBlock.from_timestamps),
        (_DURATIONS, ColumnBlock.from_durations),
    ):
        if all(isinstance(v, types) for v in present):
            values = np.zeros(arr.shape[0], dtype=np.int64)
            values[~missing] = [to_value(v).ns for v in present]
            return factory(values, (~missing).astype(np.uint8))
    if all(
        isinstance(v, (bool, int, float, np.bool_, np.integer, np.floating))
        and not isinstance(v, np.timedelta64)
        for v in present
    ):
        if all(isinstance(v, (bool, int, np.bool_, np.integer)) for v in present):
            values = np.zeros(arr.shape[0], dtype=np.int64)
            values[~missing] = [int(v) for v in present]
            return ColumnBlock.from_int64(values, (~missing).astype(np.uint8))
        values = np.full(arr.shape[0], np.nan, dtype=np.float64)
        values[~missing] = [float(v) for v in present]
        return ColumnBlock.from_float64(values)
    return ColumnBlock.from_strings(
        [None if m else (v if isinstance(v, str) else str(v)) for v, m in zip(arr, missing)]
    )


def to_column(values: Any, size: int = -1) -> ColumnBlock:
    """
    Converts a sequence of values (pandas Series, numpy array, list, scalar)
    into a single-column :class:`ColumnBlock`.

    :param values: values
    :param size: expected size, a scalar is repeated *size* times
    :return: column
    """
    if isinstance(values, ColumnBlock):
        if values.num_columns != 1:
            raise ValueError("to_column requires a single-column block.")
        return values
    if isinstance(values, pandas.Series):
        if isinstance(values.dtype, pandas.CategoricalDtype):
            values = values.astype(object)
        if isinstance(values.dtype, pandas.DatetimeTZDtype):
            values = values.dt.tz_convert("UTC").dt.tz_localize(None)
        arr = values.to_numpy()
    elif isinstance(values, np.ndarray):
        arr = values
    elif np.isscalar(values) or values is None or isinstance(values, _TIMESTAMPS + _DURATIONS):
        assert size >= 0, f"Unable to convert a scalar {values!r} without a size."
        return ColumnBlock.full(size, to_value(values))
    else:
        arr = np.array(values, dtype=object)
        if arr.ndim != 1:
            arr = np.empty(len(values), dtype=object)
            arr[:] = list(values)
    assert arr.ndim == 1, f"Only 1D arrays are supported, shape={arr.shape}"
    kind = arr.dtype.kind
    if kind == "b":
        return ColumnBlock.from_int64(np.ascontiguousarray(arr, dtype=np.int64))
    if kind in "iu":
        return ColumnBlock.from_int64(np.ascontiguousarray(arr, dtype=np.int64))
    if kind == "f":
        return ColumnBlock.from_float64(np.ascontiguousarray(arr, dtype=np.float64))
    if kind == "M":
        ns = arr.astype("datetime64[ns]")
        valid = (~np.isnat(ns)).astype(np.uint8)
        return ColumnBlock.from_timestamps(np.ascontiguousarray(ns.view(np.int64)), valid)
    if kind == "m":
        ns = arr
        if ns.dtype != np.dtype("timedelta64[ns]"):
            # A NumPy cast from larger units silently wraps on overflow.
            ns = pandas.TimedeltaIndex(arr).as_unit("ns").to_numpy()
        valid = (~np.isnat(ns)).astype(np.uint8)
        return ColumnBlock.from_durations(np.ascontiguousarray(ns.view(np.int64)), valid)
    if kind in "US":
        return ColumnBlock.from_strings([str(v) for v in arr])
    return _object_to_column(np.asarray(arr, dtype=object))


def column_to_numpy(column: ColumnBlock) -> np.ndarray:
    """
    Converts a single-column :class:`ColumnBlock` into a numpy array. Integer columns with missing
    values become float arrays, string columns become object arrays where
    missing values are ``np.nan``.
    """
    if column.num_columns != 1:
        raise ValueError("column_to_numpy requires a single-column block.")
    t = column.type
    if t == ColumnType.Float64:
        return column.to_float64()
    if t == ColumnType.Int64:
        if column.null_count() == 0:
            return column.to_int64()
        return column.to_float64()
    if t in (ColumnType.DateTime, ColumnType.Duration):
        dtype = "datetime64[ns]" if t == ColumnType.DateTime else "timedelta64[ns]"
        values = column.to_int64()
        valid = column.valid().astype(bool)
        if t == ColumnType.Duration and np.any(valid & (values == np.iinfo(np.int64).min)):
            raise ValueError("A valid duration cannot use NumPy's reserved NaT value.")
        arr = values.view(dtype)
        if not valid.all():
            arr = arr.copy()
            arr[~valid] = np.array("NaT", dtype=dtype)
        return arr
    values = column.to_strings()
    arr = np.empty(len(values), dtype=object)
    arr[:] = [np.nan if v is None else v for v in values]
    return arr


def dataframe_to_table(df: pandas.DataFrame) -> Table:
    """Converts a :class:`pandas.DataFrame` into a :class:`Table`."""
    assert all(isinstance(c, str) for c in df.columns), (
        f"The class only supports string as column names "
        f"but found {[c for c in df.columns if not isinstance(c, str)]}"
    )
    table = Table()
    if df.shape[1] == 0:
        return table
    for name in df.columns:
        table.add_column(name, to_column(df[name]))
    return table


def records_to_table(records: Sequence[Dict[str, Any]]) -> Table:
    """Converts a list of dictionaries into a :class:`Table`."""
    return dataframe_to_table(pandas.DataFrame(list(records)))


def table_to_dataframe(table: Table) -> pandas.DataFrame:
    """Converts a :class:`Table` into a :class:`pandas.DataFrame`."""
    data = {name: column_to_numpy(table.column(name)) for name in table.names}
    if not data:
        return pandas.DataFrame(index=pandas.RangeIndex(table.num_rows))
    return pandas.DataFrame(data)


def _make_index(names: List[str], levels: List[ColumnBlock]) -> pandas.Index:
    arrays = [column_to_numpy(c) for c in levels]
    pnames = [n if n else None for n in names]
    if len(arrays) == 1:
        if (
            pnames[0] is None
            and levels[0].type == ColumnType.Int64
            and np.array_equal(arrays[0], np.arange(arrays[0].shape[0]))
        ):
            return pandas.RangeIndex(arrays[0].shape[0])
        return pandas.Index(arrays[0], name=pnames[0])
    return pandas.MultiIndex.from_arrays(arrays, names=pnames)


def frame_to_dataframe(frame: Frame) -> pandas.DataFrame:
    """Converts a :class:`Frame` into a :class:`pandas.DataFrame`."""
    index = _make_index(frame.index_names, frame.index)
    columns = _make_index(frame.column_names, frame.columns)
    arrays = [column_to_numpy(c) for c in frame.data]
    if not arrays:
        return pandas.DataFrame(index=index, columns=columns)
    df = pandas.DataFrame(dict(enumerate(arrays)))
    df.index = index
    df.columns = columns
    return df
