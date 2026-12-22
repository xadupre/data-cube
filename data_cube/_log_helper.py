"""
Helpers to enumerate and open the files a :class:`data_cube.DataCube` is loaded from.
"""

import datetime
import glob
import os
import zipfile
from typing import Callable, Iterator, List, Optional, Tuple, Union, cast
import numpy as np
import pandas
from ._convert import dataframe_to_table, table_to_dataframe, to_column
from .cube_py._cubepy import Table, read_table, read_table_bytes

#: Extensions of the files read by the C++ library besides csv.
_TYPED_EXTENSIONS = (".xlsx", ".xlsm", ".parquet", ".db", ".sqlite", ".sqlite3")


def _extension(filename: str) -> str:
    return os.path.splitext(filename)[-1].lower()


def filter_data(
    df: pandas.DataFrame,
    filter_in: Optional[str] = None,
    filter_out: Optional[str] = None,
    verbose: int = 0,
) -> pandas.DataFrame:
    """
    Argument `filter` follows the syntax
    ``<column1>:<fmt1>//<column2>:<fmt2>``.

    The format is the following:

    * a value or a set of values separated by ``;``
    """
    if not filter_in and not filter_out:
        return df

    def _f(fmt):
        cond = {}
        if isinstance(fmt, str):
            cols = fmt.split("//")
            for c in cols:
                assert ":" in c, f"Unexpected value {c!r} in fmt={fmt!r}, cols={cols!r}"
                spl = c.split(":")
                assert (
                    len(spl) == 2
                ), f"Unexpected value {c!r} in fmt={fmt!r}, spl={spl}, cols={cols}"
                name, fil = spl
                cond[name] = set(fil.split(";"))
        return cond

    if filter_in:
        cond = _f(filter_in)
        assert isinstance(cond, dict), f"Unexpected type {type(cond)} for fmt={filter_in!r}"
        for k, v in cond.items():
            if k not in df.columns:
                continue
            if verbose:
                print(
                    f"[_filter_data] filter in column {k!r}, "
                    f"values {v!r} among {set(df[k].astype(str))}"
                )
            df = df[df[k].astype(str).isin(v)]

    if filter_out:
        cond = _f(filter_out)
        assert isinstance(cond, dict), f"Unexpected type {type(cond)} for fmt={filter_out!r}"
        for k, v in cond.items():
            if k not in df.columns:
                continue
            if verbose:
                print(
                    f"[_filter_data] filter out column {k!r}, "
                    f"values {v!r} among {set(df[k].astype(str))}"
                )
            df = df[~df[k].astype(str).isin(v)]
    return df


def enumerate_csv_files(
    data: Union[
        pandas.DataFrame,
        List[Union[str, Tuple[str, str, str, str]]],
        str,
        Tuple[str, str, str, str],
    ],
    verbose: int = 0,
    filtering: Optional[Callable[[str], bool]] = None,
) -> Iterator[Union[pandas.DataFrame, str, Tuple[str, str, str, str]]]:
    """
    Enumerates files considered for the aggregation.
    Only csv, Excel (xlsx), Parquet and SQLite (db, sqlite) files are considered.
    If a zip file is given, the function digs into the zip files and
    loops over the candidates.

    :param data: dataframe with the raw data or a file or list of files
    :param verbose: verbosity
    :param filtering: function to filter in or out files in zip files,
        must return true to keep the file, false to skip it.
    :return: a generator yielding tuples with the filename, date, full path and zip file

    data can contains:
    * a dataframe
    * a string for a filename, zip or any of the formats above
    * a list of string
    * a tuple
    """
    if not isinstance(data, list):
        data = [data]  # pyrefly: ignore[bad-assignment]
    for itn, filename in enumerate(data):  # pyrefly: ignore[bad-argument-type]
        if isinstance(filename, (pandas.DataFrame, Table)):
            if verbose:
                print(f"[enumerate_csv_files] data[{itn}] is a dataframe")
            yield filename
            continue

        if isinstance(filename, tuple):
            # A file in a zipfile
            if verbose:
                print(f"[enumerate_csv_files] data[{itn}] is {filename!r}")
            assert len(filename) == 4, f"unexpected tuple value {filename!r}"
            yield cast(Tuple[str, str, str, str], filename)
            continue

        assert isinstance(filename, str), f"unexpected type {type(filename)} for filename"
        if os.path.exists(filename):
            ext = _extension(filename)
            if ext == ".csv" or ext in _TYPED_EXTENSIONS:
                if verbose:
                    print(f"[enumerate_csv_files] data[{itn}] is a {ext[1:]} file: {filename!r}]")
                dt = datetime.datetime.fromtimestamp(os.stat(filename).st_mtime)
                du = dt.strftime("%Y-%m-%d %H:%M:%S")
                yield (os.path.split(filename)[-1], du, filename, "")
                continue

            if ext == ".zip":
                if verbose:
                    print(f"[enumerate_csv_files] data[{itn}] is a zip file: {filename!r}]")
                zf = zipfile.ZipFile(filename, "r")
                for ii, info in enumerate(zf.infolist()):
                    name = info.filename
                    ext = _extension(name)
                    if filtering is None:
                        if ext != ".csv" and ext not in _TYPED_EXTENSIONS:
                            continue
                    elif not filtering(name):
                        continue
                    if verbose:
                        print(
                            f"[enumerate_csv_files] data[{itn}][{ii}] is a "
                            f"{ext[1:]} file: {name!r}]"
                        )
                    if ext not in _TYPED_EXTENSIONS:
                        # We check the first line is ok.
                        with zf.open(name) as zzf:
                            first_line = zzf.readline()
                        if b"," not in first_line:
                            continue
                    yield (
                        os.path.split(name)[-1],
                        "%04d-%02d-%02d %02d:%02d:%02d" % info.date_time,
                        name,
                        filename,
                    )
                zf.close()
                continue

            raise AssertionError(f"Unexpected format {filename!r}, cannot read it.")

        # filename is a pattern.
        found = glob.glob(filename)
        if verbose and not found:
            print(f"[enumerate_csv_files] unable to find file in {filename!r}")
        for ii, f in enumerate(found):
            if verbose:
                print(f"[enumerate_csv_files] data[{itn}][{ii}] {f!r} from {filename!r}")
            yield from enumerate_csv_files(f, verbose=verbose, filtering=filtering)


def open_dataframe(
    data: Union[str, Tuple[str, str, str, str], pandas.DataFrame],
) -> pandas.DataFrame:
    """
    Opens a filename defined by function
    :func:`data_cube._log_helper.enumerate_csv_files`.

    :param data: a dataframe, a filename, a tuple indicating the file is coming
        from a zip file
    :return: a dataframe
    """
    if isinstance(data, pandas.DataFrame):
        return data
    name = data[2] if isinstance(data, tuple) else data
    if isinstance(name, str) and _extension(name) in _TYPED_EXTENSIONS:
        return table_to_dataframe(open_table(data))
    if isinstance(data, str):
        df = pandas.read_csv(data, low_memory=False)
        return pandas.concat([df, pandas.DataFrame({"RAWFILENAME": [data] * len(df)})], axis=1)
    if isinstance(data, tuple):
        if not data[-1]:
            df = pandas.read_csv(data[2], low_memory=False)
            return pandas.concat(
                [df, pandas.DataFrame({"RAWFILENAME": [data[2]] * len(df)})], axis=1
            )
        zf = zipfile.ZipFile(data[-1])
        with zf.open(data[2]) as f:
            df = pandas.read_csv(f, low_memory=False)
            rawfilename = f"{data[-1]}/{data[2]}"
        zf.close()
        return pandas.concat(
            [df, pandas.DataFrame({"RAWFILENAME": [rawfilename] * len(df)})], axis=1
        )

    raise ValueError(f"Unexpected value for data: {data!r}")


def align_dataframe_with(
    df: pandas.DataFrame, baseline: pandas.DataFrame, fill_value: float = 0
) -> Optional[pandas.DataFrame]:
    """
    Modifies the first dataframe *df* to get the exact same number of columns and rows.
    They must share the same levels on both axes. Empty cells are filled with 0.
    We only keep the numerical columns. The function return None if the output is empty.
    """
    df = df.select_dtypes(include="number")
    if df.shape[1] == 0:
        return None
    bool_cols = list(df.select_dtypes(include="bool").columns)
    if bool_cols:
        df[bool_cols] = df[bool_cols].astype(int)
    assert df.columns.names == baseline.columns.names or df.index.names == baseline.index.names, (
        f"Levels mismatch, expected index.names={baseline.index.names}, "
        f"expected columns.names={baseline.columns.names}, "
        f"got index.names={df.index.names}, "
        f"got columns.names={df.columns.names}"
    )
    dtypes = set(df[c].dtype for c in df.columns)
    assert all(
        np.issubdtype(dt, np.number) for dt in dtypes  # pyrefly: ignore[bad-argument-type]
    ), (
        f"All columns in the first dataframe are expected to share "
        f"the same type or be at least numerical but got {dtypes}\n{df}"
    )
    common_index = df.index.intersection(baseline.index)
    cp = pandas.DataFrame(float(fill_value), index=baseline.index, columns=baseline.columns)
    for c in df.columns:
        if c not in cp.columns or not np.issubdtype(
            df[c].dtype, np.number  # pyrefly: ignore[bad-argument-type]
        ):
            continue
        cp.loc[common_index, c] = df.loc[common_index, c].astype(cp[c].dtype)
    return cp


def open_table(data: Union[str, Tuple[str, str, str, str], pandas.DataFrame, Table]) -> Table:
    """
    Opens a filename defined by function :func:`enumerate_csv_files`
    with the C++ readers and adds a column ``RAWFILENAME``. The extension selects
    the reader: ``.xlsx``, ``.parquet``, ``.db``, ``.sqlite``, csv for the others.
    The first sheet of a workbook is read, a SQLite database must have a single table.

    :param data: a dataframe, a table, a filename, a tuple indicating the file is coming
        from a zip file
    :return: a :class:`Table`
    """
    if isinstance(data, Table):
        return data
    if isinstance(data, pandas.DataFrame):
        return dataframe_to_table(data)
    if isinstance(data, str):
        table = read_table(data)
        rawfilename = data
    elif isinstance(data, tuple):
        if not data[-1]:
            table = read_table(data[2])
            rawfilename = data[2]
        else:
            with zipfile.ZipFile(data[-1]) as zf, zf.open(data[2]) as f:
                table = read_table_bytes(f.read(), data[2])
            rawfilename = f"{data[-1]}/{data[2]}"
    else:
        raise ValueError(f"Unexpected value for data: {data!r}")
    table.add_column("RAWFILENAME", to_column(rawfilename, table.num_rows))
    return table
