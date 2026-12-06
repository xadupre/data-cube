"""
Conversions between pandas objects and the C++ structures
(:class:`ColumnBlock`, :class:`Table`, :class:`Frame`).
"""

import datetime
from typing import Any, Dict, List, Sequence
import numpy as np
import pandas
import ml_dtypes
from .cube_py._cubepy import ColumnBlock, ColumnType, Duration, Frame, Table, Timestamp

_TIMESTAMPS = (Timestamp, datetime.date, np.datetime64)
_DURATIONS = (Duration, datetime.timedelta, np.timedelta64)

_NUMERIC_DTYPES = {
    ColumnType.FLOAT: np.dtype("float32"),
    ColumnType.UINT8: np.dtype("uint8"),
    ColumnType.INT8: np.dtype("int8"),
    ColumnType.UINT16: np.dtype("uint16"),
    ColumnType.INT16: np.dtype("int16"),
    ColumnType.INT32: np.dtype("int32"),
    ColumnType.INT64: np.dtype("int64"),
    ColumnType.BOOL: np.dtype("bool"),
    ColumnType.FLOAT16: np.dtype("float16"),
    ColumnType.DOUBLE: np.dtype("float64"),
    ColumnType.UINT32: np.dtype("uint32"),
    ColumnType.UINT64: np.dtype("uint64"),
    ColumnType.COMPLEX64: np.dtype("complex64"),
    ColumnType.COMPLEX128: np.dtype("complex128"),
    ColumnType.BFLOAT16: np.dtype(ml_dtypes.bfloat16),
    ColumnType.FLOAT8E4M3FN: np.dtype(ml_dtypes.float8_e4m3fn),
    ColumnType.FLOAT8E4M3FNUZ: np.dtype(ml_dtypes.float8_e4m3fnuz),
    ColumnType.FLOAT8E5M2: np.dtype(ml_dtypes.float8_e5m2),
    ColumnType.FLOAT8E5M2FNUZ: np.dtype(ml_dtypes.float8_e5m2fnuz),
    ColumnType.UINT4: np.dtype(ml_dtypes.uint4),
    ColumnType.INT4: np.dtype(ml_dtypes.int4),
    ColumnType.FLOAT4E2M1: np.dtype(ml_dtypes.float4_e2m1fn),
    ColumnType.FLOAT8E8M0: np.dtype(ml_dtypes.float8_e8m0fnu),
    ColumnType.UINT2: np.dtype(ml_dtypes.uint2),
    ColumnType.INT2: np.dtype(ml_dtypes.int2),
    ColumnType.FLOAT6E2M3: np.dtype(ml_dtypes.float6_e2m3fn),
    ColumnType.FLOAT6E3M2: np.dtype(ml_dtypes.float6_e3m2fn),
}
_NUMERIC_TYPES = {dtype: coltype for coltype, dtype in _NUMERIC_DTYPES.items()}


def _is_missing(value: Any) -> bool:
    if value is None:
        return True
    if isinstance(value, np.generic) and value.dtype in _NUMERIC_TYPES:
        return bool(np.isnan(value))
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
    if isinstance(value, (complex, np.complexfloating)):
        return complex(value)
    if isinstance(value, np.generic) and value.dtype in _NUMERIC_TYPES:
        return float(value) if value.dtype.name.startswith(("float", "bfloat")) else int(value)
    if isinstance(value, str):
        return value
    if isinstance(value, _TIMESTAMPS):
        ts = pandas.Timestamp(value)
        if ts.tzinfo is not None:
            ts = ts.tz_convert("UTC").tz_localize(None)
        return Timestamp(int(ts.as_unit("ns").value))
    return str(value)


def _object_to_column(arr: np.ndarray) -> ColumnBlock:
    missing = np.array([_is_missing(v) for v in arr], dtype=bool)
    present = arr[~missing]
    if present.size == 0:
        return ColumnBlock.from_float64(np.full(arr.shape[0], np.nan, dtype=np.float64))
    if any(isinstance(v, (complex, np.complexfloating)) for v in present) and all(
        isinstance(
            v, (bool, int, float, complex, np.bool_, np.integer, np.floating, np.complexfloating)
        )
        for v in present
    ):
        return ColumnBlock.from_values([None if m else to_value(v) for v, m in zip(arr, missing)])
    if all(isinstance(v, np.generic) and v.dtype == present[0].dtype for v in present):
        dtype = present[0].dtype
        if dtype in _NUMERIC_TYPES:
            values = np.zeros(arr.shape[0], dtype=dtype)
            values[~missing] = present
            return ColumnBlock.from_numeric(
                _NUMERIC_TYPES[dtype], values.view(np.uint8), (~missing).astype(np.uint8)
            )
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
            if any(int(v) > np.iinfo(np.int64).max for v in present):
                if all(int(v) >= 0 for v in present):
                    values = np.zeros(arr.shape[0], dtype=np.uint64)
                    values[~missing] = [int(v) for v in present]
                    return ColumnBlock.from_numeric(
                        ColumnType.UINT64, values.view(np.uint8), (~missing).astype(np.uint8)
                    )
                column = ColumnBlock(ColumnType.Object, arr.shape[0])
                for i, value in enumerate(arr):
                    column.set(i, to_value(value))
                return column
            values = np.zeros(arr.shape[0], dtype=np.int64)
            values[~missing] = [int(v) for v in present]
            return ColumnBlock.from_int64(values, (~missing).astype(np.uint8))
        values = np.full(arr.shape[0], np.nan, dtype=np.float64)
        values[~missing] = [float(v) for v in present]
        return ColumnBlock.from_float64(values)
    if any(isinstance(v, _TIMESTAMPS + _DURATIONS + (complex,)) for v in present):
        column = ColumnBlock(ColumnType.Object, arr.shape[0])
        for i, value in enumerate(arr):
            column.set(i, to_value(value))
        return column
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
    dtype = arr.dtype.newbyteorder("=")
    if dtype in _NUMERIC_TYPES:
        native = np.ascontiguousarray(arr, dtype=dtype)
        storage = native.astype(np.uint8) if kind == "b" else native.view(np.uint8)
        return ColumnBlock.from_numeric(_NUMERIC_TYPES[dtype], storage)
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
    if t in _NUMERIC_DTYPES:
        arr = column.to_numeric_bytes().view(_NUMERIC_DTYPES[t])
        missing = ~column.valid().astype(bool)
        if missing.any():
            if (
                arr.dtype.kind in "biu"
                or arr.dtype.name.startswith(("int", "uint"))
                or t in (ColumnType.FLOAT4E2M1, ColumnType.FLOAT6E2M3, ColumnType.FLOAT6E3M2)
            ):
                # Object arrays keep uint64 values exact when a mask is needed.
                arr = arr.astype(object)
            arr[missing] = np.nan
        return arr
    if t in (ColumnType.DateTime, ColumnType.Duration):
        dtype = "datetime64[ns]" if t == ColumnType.DateTime else "timedelta64[ns]"
        values = column.to_int64()
        valid = column.valid().astype(bool)
        if np.any(valid & (values == np.iinfo(np.int64).min)):
            raise ValueError("A valid temporal value cannot use NumPy's reserved NaT value.")
        arr = values.view(dtype)
        if not valid.all():
            arr = arr.copy()
            arr[~valid] = np.array("NaT", dtype=dtype)
        return arr
    if t == ColumnType.Object:
        values = column.to_list()
        arr = np.empty(len(values), dtype=object)
        arr[:] = [_scalar_to_python(v) for v in values]
        return arr
    values = column.to_strings()
    arr = np.empty(len(values), dtype=object)
    arr[:] = [np.nan if v is None else v for v in values]
    return arr


def _scalar_to_python(value: Any) -> Any:
    if isinstance(value, (Timestamp, Duration)):
        if value.ns == np.iinfo(np.int64).min:
            raise ValueError("A valid temporal value cannot use NumPy's reserved NaT value.")
        factory = pandas.Timestamp if isinstance(value, Timestamp) else pandas.Timedelta
        return factory(value.ns, unit="ns")
    return np.nan if value is None else value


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
