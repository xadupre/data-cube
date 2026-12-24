import datetime
import io
import os
import sqlite3
import textwrap
import unittest
import zipfile
import numpy as np
import pandas
import ml_dtypes
from data_cube.ext_test_case import ExtTestCase, hide_stdout, skipif_ci_windows
from data_cube._log_helper import filter_data
from data_cube import DataCube, CubePlot, CubeViewDef, breaking_last_point, mann_kendall
from data_cube import (
    ColumnBlock,
    ColumnType,
    Duration,
    FileSource,
    ReadCancelled,
    ReadStep,
    Table,
    Timestamp,
    column_to_numpy,
    concat_tables,
    enumerate_files,
    excel_sheets,
    read_csv,
    read_excel,
    read_files,
    read_parquet,
    read_parquet_bytes,
    read_sqlite,
    read_tables,
    table_to_dataframe,
    to_column,
)


class TestColumnBlock(unittest.TestCase):
    def test_all_onnx_numeric_types(self):
        types = [
            ("float32", ColumnType.FLOAT),
            ("uint8", ColumnType.UINT8),
            ("int8", ColumnType.INT8),
            ("uint16", ColumnType.UINT16),
            ("int16", ColumnType.INT16),
            ("int32", ColumnType.INT32),
            ("int64", ColumnType.INT64),
            ("bool", ColumnType.BOOL),
            ("float16", ColumnType.FLOAT16),
            ("float64", ColumnType.DOUBLE),
            ("uint32", ColumnType.UINT32),
            ("uint64", ColumnType.UINT64),
            ("complex64", ColumnType.COMPLEX64),
            ("complex128", ColumnType.COMPLEX128),
            (ml_dtypes.bfloat16, ColumnType.BFLOAT16),
            (ml_dtypes.float8_e4m3fn, ColumnType.FLOAT8E4M3FN),
            (ml_dtypes.float8_e4m3fnuz, ColumnType.FLOAT8E4M3FNUZ),
            (ml_dtypes.float8_e5m2, ColumnType.FLOAT8E5M2),
            (ml_dtypes.float8_e5m2fnuz, ColumnType.FLOAT8E5M2FNUZ),
            (ml_dtypes.uint4, ColumnType.UINT4),
            (ml_dtypes.int4, ColumnType.INT4),
            (ml_dtypes.float4_e2m1fn, ColumnType.FLOAT4E2M1),
            (ml_dtypes.float8_e8m0fnu, ColumnType.FLOAT8E8M0),
            (ml_dtypes.uint2, ColumnType.UINT2),
            (ml_dtypes.int2, ColumnType.INT2),
            (ml_dtypes.float6_e2m3fn, ColumnType.FLOAT6E2M3),
            (ml_dtypes.float6_e3m2fn, ColumnType.FLOAT6E3M2),
        ]
        from data_cube.cube_py._cubepy import aggregate

        for dtype, coltype in types:
            with self.subTest(dtype=dtype):
                values = np.ones(3, dtype=dtype)
                column = to_column(values)
                self.assertEqual(coltype, column.type)
                actual = column_to_numpy(column)
                self.assertEqual(values.dtype, actual.dtype)
                np.testing.assert_array_equal(values, actual)
                self.assertEqual(3, aggregate(column, [0, 1, 2], "sum"))
                self.assertEqual(1, aggregate(column, [0, 1, 2], "mean"))
                cast = to_column(np.ones(3)).cast(coltype)
                self.assertEqual(coltype, cast.type)
                np.testing.assert_array_equal(values, column_to_numpy(cast))
                snapshot = column.take([2, 0, 1])
                snapshot.set(1, None)
                self.assertEqual(0, column.null_count())
                self.assertEqual(1, snapshot.null_count())
                self.assertTrue(np.isnan(column_to_numpy(snapshot)[1]))
                table = Table()
                table.add_column("a", column)
                table.add_column("b", snapshot)
                table.consolidate()
                self.assertEqual(2, table.blocks(coltype)[0].num_columns)
                self.assertEqual(coltype, table.column("b").type)
                self.assertTrue(table.column("b").is_null(1))

    def test_uint64_exact_and_complex_reductions(self):
        from data_cube.cube_py._cubepy import aggregate

        values = np.array([2**64 - 1, 2**63 + 1], dtype="uint64")
        column = to_column(values)
        self.assertEqual([2**64 - 1, 2**63 + 1], column.to_list())
        np.testing.assert_array_equal(values, column_to_numpy(column))
        column.set(0, 2**64 - 2)
        self.assertEqual(2**64 - 2, column[0])
        column.set(1, None)
        self.assertEqual(2**64 - 2, column_to_numpy(column)[0])
        self.assertEqual(2**64 - 2, aggregate(column, [0, 1], "sum"))
        self.assertEqual(2**64 - 2, column.reduce("sum"))
        with self.assertRaises(OverflowError):
            aggregate(to_column(values), [0, 1], "sum")
        with self.assertRaises(OverflowError):
            aggregate(to_column(np.array([2**63 - 1, 1], dtype="int64")), [0, 1], "sum")
        complex_values = np.array([1 + 2j, 3 + 4j, complex("nan")], dtype="complex64")
        column = to_column(complex_values)
        self.assertEqual([1 + 2j, 3 + 4j, None], column.to_list())
        np.testing.assert_array_equal(complex_values, column_to_numpy(column))
        self.assertEqual(4 + 6j, aggregate(column, [0, 1, 2], "sum"))
        self.assertEqual(2 + 3j, aggregate(column, [0, 1, 2], "mean"))
        self.assertEqual(4.0, aggregate(column, [0, 1, 2], "var"))
        with self.assertRaises(ValueError):
            column.cast(ColumnType.DOUBLE)
        sequence = to_column([1 + 2j, 3 + 4j])
        self.assertEqual(ColumnType.COMPLEX128, sequence.type)
        self.assertEqual(4 + 6j, aggregate(sequence, [0, 1], "sum"))
        self.assertEqual(2 + 3j, aggregate(sequence, [0, 1], "mean"))
        sequence = to_column([np.complex64(1 + 2j), None])
        self.assertEqual(ColumnType.COMPLEX64, sequence.type)
        self.assertEqual([1 + 2j, None], sequence.to_list())
        np.testing.assert_array_equal(
            np.array([1 + 2j, np.nan + 1j * np.nan], dtype=np.complex64),
            column_to_numpy(sequence),
        )

    def test_reduce_full_column(self):
        for dtype in ("float16", "float32", "float64"):
            with self.subTest(dtype=dtype):
                column = to_column(np.array([np.nan, 4, 99, 1, 2, 2, np.nan], dtype=dtype))
                column.set(2, None)
                self.assertEqual(4, column.reduce("first"))
                self.assertEqual(2, column.reduce("last"))
                self.assertEqual(7, column.reduce("size"))
                self.assertEqual(3, column.reduce("nunique"))
                self.assertEqual(9, column.reduce("sum"))
                self.assertAlmostEqual(19 / 12, column.reduce("var"))
                all_missing = to_column(np.array([np.nan], dtype=dtype))
                self.assertEqual(0, all_missing.reduce("count"))
                self.assertIsNone(all_missing.reduce("min"))
                self.assertTrue(np.isnan(all_missing.reduce("mean")))
        with self.assertRaisesRegex(ValueError, "requires a single-column block"):
            ColumnBlock(ColumnType.Float64, 3, 2).reduce("size")
        with self.assertRaisesRegex(ValueError, "Unsupported aggregation"):
            column.reduce("missing_operation")

    def test_float16_reduce_widens_arithmetic(self):
        column = to_column(np.array([65504, 65504, np.nan, 0], dtype="float16"))
        self.assertEqual(131008, column.reduce("sum"))
        self.assertEqual(131008 / 3, column.reduce("mean"))
        self.assertEqual(65504**2 / 3, column.reduce("var"))

    def test_numeric_byteorder_and_strides(self):
        for dtype in (">i2", ">f4", ">c16"):
            with self.subTest(dtype=dtype):
                values = np.array([1, 9, 2, 8], dtype=dtype)[::2]
                actual = column_to_numpy(to_column(values))
                self.assertEqual(values.dtype.newbyteorder("="), actual.dtype)
                np.testing.assert_array_equal(values, actual)
        values = np.array([3, 0, 9], dtype=np.uint8).view(np.bool_)
        self.assertEqual([True, False, True], to_column(values).to_list())
        self.assertEqual([2**64 - 1, None], to_column([np.uint64(2**64 - 1), None]).to_list())
        self.assertEqual([2**64 - 1, -1], to_column([2**64 - 1, -1]).to_list())
        column = to_column([ml_dtypes.float8_e4m3fn(1), None])
        self.assertEqual(ColumnType.FLOAT8E4M3FN, column.type)
        self.assertTrue(np.isnan(column_to_numpy(column)[1]))

    def test_duration_round_trip(self):
        large = 2**53 + 1
        a = np.array([large, 0, -3], dtype="timedelta64[ns]")
        a[1] = np.timedelta64("NaT", "ns")
        col = to_column(a)
        self.assertEqual(ColumnType.Duration, col.type)
        self.assertEqual([Duration(large), None, Duration(-3)], col.to_list())
        np.testing.assert_array_equal(a, column_to_numpy(col))
        self.assertEqual(
            [Duration(3), None, Duration(-1000)],
            to_column(
                [np.timedelta64(3, "ns"), pandas.NaT, datetime.timedelta(microseconds=-1)]
            ).to_list(),
        )
        self.assertEqual([Duration(3)] * 2, to_column(np.timedelta64(3, "ns"), 2).to_list())
        self.assertEqual([Duration(-1_000_000_000)], to_column(np.array([-1], "m8[s]")).to_list())
        with self.assertRaises(pandas.errors.OutOfBoundsTimedelta):
            to_column(np.array([10**12], "m8[s]"))

    def test_duration_reserved_nat_value(self):
        nat_value = np.iinfo(np.int64).min
        valid = ColumnBlock.from_durations(np.array([nat_value]), np.array([1], dtype=np.uint8))
        with self.assertRaisesRegex(ValueError, "reserved NaT value"):
            column_to_numpy(valid)
        missing = ColumnBlock.from_durations(np.array([nat_value]), np.array([0], dtype=np.uint8))
        self.assertTrue(np.isnat(column_to_numpy(missing)[0]))
        for value in (Duration(nat_value), Timestamp(nat_value)):
            with self.subTest(value=value):
                mixed = ColumnBlock(ColumnType.Object, 2)
                mixed.set(0, value)
                mixed.set(1, 1.0)
                with self.assertRaisesRegex(ValueError, "reserved NaT value"):
                    column_to_numpy(mixed)

    def test_string_blocks_keep_decoded_values_and_missing_mask(self):
        table = Table()
        table.add_column("a", ColumnBlock.from_strings(["x", None, "x"]))
        table.add_column("b", ColumnBlock.from_strings(["", "x", None]))
        table.consolidate(ColumnType.String)
        block = table.blocks(ColumnType.String)[0]
        self.assertEqual(["x", None, "x", "", "x", None], block.to_list())
        self.assertEqual([1, 0, 1, 1, 1, 0], block.valid().tolist())

        snapshot = table.column("b")
        snapshot.set(1, "new")
        self.assertEqual(["", "new", None], snapshot.to_list())
        self.assertEqual(["", "x", None], table.column("b").to_list())

    def test_column_major_and_snapshots(self):
        block = ColumnBlock(ColumnType.Int64, 2, 2)
        block.set(0, 0, 1)
        block.set(1, 0, 2)
        block.set(0, 1, 3)
        self.assertEqual((2, 2), (block.num_rows, block.num_columns))
        self.assertEqual([1, 2, 3, 0], block.to_int64().tolist())
        self.assertEqual([1, 1, 1, 0], block.valid().tolist())
        self.assertEqual([1, 2, 3, None], block.to_list())
        self.assertIsNone(block.get(1, 1))

        table = Table()
        table.add_column("a", block.column(0))
        table.add_column("s", ColumnBlock.from_strings(["x", None]))
        table.add_column("b", block.column(1))
        self.assertEqual(["a", "s", "b"], table.names)
        self.assertEqual(2, len(table.blocks(ColumnType.Int64)))
        table.consolidate(ColumnType.Int64)
        physical = table.blocks(ColumnType.Int64)[0]
        self.assertEqual([1, 2, 3, 0], physical.to_int64().tolist())
        physical.set(0, 0, 99)
        snapshot = table.column("b")
        snapshot.set(0, 9)
        self.assertEqual(1, table.column("a")[0])
        self.assertEqual(3, table.column("b")[0])
        table.drop_column("b")
        self.assertEqual(9, snapshot[0])
        with self.assertRaises(ValueError):
            table.add_column("invalid", block)
        with self.assertRaises(ValueError):
            to_column(block)
        with self.assertRaises(ValueError):
            column_to_numpy(block)
        with self.assertRaises(ValueError):
            table.add_block(["x", "x"], block)

        multi = Table()
        multi.add_block(["a", "b"], block)
        self.assertEqual(2, multi.blocks(ColumnType.Int64)[0].num_columns)
        block.set(0, 0, 8)
        self.assertEqual(1, multi.column("a")[0])


class TestDataCube(ExtTestCase):
    def test_subcube_matches_materialized_filter(self):
        frame = pandas.DataFrame(
            {
                "score": np.array([1, 2, np.nan, np.nan, 5, 6], dtype=np.float32),
                "date": pandas.to_datetime(["2025-01-01"] * 3 + ["2025-01-02"] * 3),
                "run": ["a", "b", None, "a", "b", None],
                "elapsed": pandas.to_timedelta([1, 2, None, None, 5, 6], unit="ns"),
                "label": ["one", "two", None, None, "five", "six"],
            }
        )
        values = ["score", "elapsed", "label"]
        cube = DataCube(frame, keys=["run"], values=values).load()
        table = cube.cpp.data
        pivot = CubeViewDef(["date"], values)
        aggregated = CubeViewDef(
            ["date"],
            values,
            key_agg=["run"],
            agg_args={"score": "mean", "elapsed": "sum", "label": "first"},
            agg_multi={"total": lambda data: data["score"].sum()},
            dropna=False,
        )
        for selection, positions in (
            (slice(1, 5), [1, 2, 3, 4]),
            ([5, 0, 2, 1], [5, 0, 2, 1]),
            (slice(None, None, -2), [5, 3, 1]),
            ([], []),
        ):
            with self.subTest(selection=selection):
                subcube = cube.subcube(selection)
                reference = DataCube(
                    table.take(positions), keys=cube.keys_no_time, values=values
                ).load()
                self.assertEqual(cube.columns, subcube.columns)
                selected_table = subcube.cpp.data
                for name in cube.columns:
                    self.assertEqual(table.column(name).type, selected_table.column(name).type)
                self.assertEqual(reference.keys_with_nans, subcube.keys_with_nans)
                self.assertEqual(reference.n_unique_for_key, subcube.n_unique_for_key)
                pandas.testing.assert_frame_equal(reference.data, subcube.data)
                pandas.testing.assert_frame_equal(reference.data, subcube.materialize().data)
                pandas.testing.assert_frame_equal(reference.view(pivot), subcube.view(pivot))
                pandas.testing.assert_frame_equal(
                    reference.view(aggregated), subcube.view(aggregated)
                )
        child = cube.subcube([5, 1, 5]).subcube(slice(1, None))
        expected = cube.data.iloc[[1, 5]].reset_index(drop=True)
        with self.assertRaises(IndexError):
            cube.subcube([-1])
        with self.assertRaises(IndexError):
            cube.subcube([6])
        del cube, table, subcube, selected_table
        self.assertIs(child, child.load())
        pandas.testing.assert_frame_equal(expected, child.data)

    def test_uint64_side_by_side_comparisons_are_exact(self):
        first = 2**53
        df = pandas.DataFrame(
            {
                "date": pandas.to_datetime(["2025-01-01"] * 2),
                "run": ["A", "B"],
                "model": ["M1", "M1"],
                "value": np.array([first, first + 1], dtype=np.uint64),
            }
        )
        cube = DataCube(df, keys=["run", "model"], values=["value"]).load()
        _, _, col = cube.sbs(dict(A=dict(run="A"), B=dict(run="B")))
        self.assertEqual(1, col[("value", "A<B", "")].iloc[0])
        self.assertEqual(0, col[("value", "A==B", "")].iloc[0])

    def test_numeric_dtype_views_and_comparisons(self):
        for dtype in (np.float32, np.uint64, ml_dtypes.float6_e2m3fn, np.complex64):
            with self.subTest(dtype=dtype):
                values = np.array([1, 2, 3, 4] * 3, dtype=dtype)
                expected = 2.0
                if dtype == np.complex64:
                    values += 1j
                    expected += 1j
                df = pandas.DataFrame(
                    {
                        "date": pandas.to_datetime(
                            ["2025-01-01"] * 4 + ["2025-01-02"] * 4 + ["2025-01-03"] * 4
                        ),
                        "run": ["A", "B", "A", "B"] * 3,
                        "model": ["M1", "M1", "M2", "M2"] * 3,
                        "value": values,
                    }
                )
                cube = DataCube(df, keys=["run", "model"], values=["value"]).load()
                _, agg, col = cube.sbs(dict(A=dict(run="A"), B=dict(run="B")))
                self.assertEqual(
                    expected, agg.loc[(pandas.Timestamp("2025-01-01"), "value"), ("A", "A")]
                )
                self.assertEqual(1, col[("value", "A<B", "")].iloc[0])
                if dtype == np.complex64:
                    with self.assertRaisesRegex(ValueError, "requires real-valued metrics"):
                        cube.cube_time()
                else:
                    self.assertEqual([0] * 4, cube.cube_time().data["value"].tolist())

    def test_temporal_view(self):
        dates = pandas.to_datetime(
            ["2025-01-01T00:00:00.000000003", "2025-01-01T00:00:00.000000001"]
        )
        df = pandas.DataFrame(
            {
                "date": dates.repeat(2),
                "run": ["a", "b", "a", "b"],
                "elapsed": np.array([2**53 + 1, 2, -4, -(2**63)], dtype="timedelta64[ns]"),
                "finished": pandas.Series([pandas.NaT] * 4, dtype="datetime64[ns]"),
            }
        )
        cube = DataCube(df, keys=["run"], values=["elapsed", "finished"]).load()
        elapsed = cube.view(
            CubeViewDef(["date"], ["elapsed"], key_agg=["run"], agg_args="sum", dropna=False)
        )
        finished = cube.view(
            CubeViewDef(["date"], ["finished"], key_agg=["run"], agg_args="mean", dropna=False)
        )
        time_index = elapsed.index.get_level_values("date")
        self.assertIsInstance(time_index, pandas.DatetimeIndex)
        self.assertEqual(list(dates[::-1]), time_index.tolist())
        self.assertEqual([-4, 2**53 + 3], elapsed["VALUE"].to_numpy().view("int64").tolist())
        self.assertEqual(np.dtype("datetime64[ns]"), finished["VALUE"].dtype)
        self.assertTrue(finished["VALUE"].isna().all())
        latest = DataCube(df, keys=["run"], values=["elapsed"], recent=True).load()
        self.assertEqual([dates[0], dates[0]], latest.data["date"].tolist())
        self.assertEqual(Timestamp(dates[0].value), latest.cpp.data.column("date")[0])

    def test_sbs_duration_metrics(self):
        df = pandas.DataFrame(
            {
                "date": pandas.to_datetime(["2025-01-01"] * 4 + ["2025-01-02"] * 4),
                "run": ["A", "B", "A", "B"] * 2,
                "model": ["M1", "M1", "M2", "M2"] * 2,
                "elapsed": np.array(
                    [10, 5, 14, np.iinfo(np.int64).min, 20, 25, np.iinfo(np.int64).min, 28],
                    dtype="timedelta64[ns]",
                ),
                "score": [1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0],
            }
        )
        configs = dict(A=dict(run="A"), B=dict(run="B"))

        duration_cube = DataCube(
            df, keys=["run", "model"], values=["elapsed"], time="date"
        ).load()
        raw, agg, col = duration_cube.sbs(configs)
        self.assertIn("elapsed", raw.index.get_level_values("METRICS"))
        self.assertIn("elapsed", agg.index.get_level_values("METRICS"))
        self.assertEqual(
            pandas.Timedelta(12, unit="ns"),
            agg.loc[(pandas.Timestamp("2025-01-01"), "elapsed"), ("A", "A")],
        )
        self.assertEqual(
            pandas.Timedelta(5, unit="ns"),
            agg.loc[(pandas.Timestamp("2025-01-01"), "elapsed"), ("B", "B")],
        )
        self.assertEqual(
            pandas.Timedelta(20, unit="ns"),
            agg.loc[(pandas.Timestamp("2025-01-02"), "elapsed"), ("A", "A")],
        )
        self.assertEqual(
            pandas.Timedelta(26, unit="ns"),
            agg.loc[(pandas.Timestamp("2025-01-02"), "elapsed"), ("B", "B")],
        )
        elapsed = col.xs("elapsed", axis=1, level="METRICS")
        elapsed_a = elapsed["A"].iloc[:, 0]
        self.assertEqual("timedelta64[ns]", str(elapsed_a.dtype))
        np.testing.assert_array_equal(
            np.array([10, 20, 14, np.iinfo(np.int64).min], dtype="timedelta64[ns]"),
            elapsed_a.to_numpy(),
        )
        self.assertEqual(
            1, col.loc[("M2", pandas.Timestamp("2025-01-01")), ("elapsed", "A∧∅B", "")]
        )
        self.assertEqual(
            pandas.Timedelta(0, unit="ns"),
            col.loc[("M2", pandas.Timestamp("2025-01-01")), ("elapsed", "A*(A∧B)", "")],
        )
        self.assertEqual(
            1, col.loc[("M2", pandas.Timestamp("2025-01-02")), ("elapsed", "∅A∧B", "")]
        )
        self.assertEqual(
            pandas.Timedelta(0, unit="ns"),
            col.loc[("M2", pandas.Timestamp("2025-01-02")), ("elapsed", "B*(A∧B)", "")],
        )

        mixed_cube = DataCube(
            df, keys=["run", "model"], values=["elapsed", "score"], time="date"
        ).load()
        raw, agg, col = mixed_cube.sbs(configs)
        for frame in (raw, agg):
            self.assertIn("elapsed", frame.index.get_level_values("METRICS"))
            self.assertIn("score", frame.index.get_level_values("METRICS"))
        date = pandas.Timestamp("2025-01-01")
        self.assertIsInstance(agg.loc[(date, "score"), ("A", "A")], (float, np.floating))
        self.assertEqual(2.0, agg.loc[(date, "score"), ("A", "A")])
        self.assertIsInstance(agg.loc[(date, "elapsed"), ("A", "A")], pandas.Timedelta)
        self.assertEqual(pandas.Timedelta(12, unit="ns"), agg.loc[(date, "elapsed"), ("A", "A")])
        self.assertIsInstance(raw.loc[("score", "M1", date), ("A", "A")], (float, np.floating))
        self.assertEqual(1.0, raw.loc[("score", "M1", date), ("A", "A")])
        self.assertIsInstance(raw.loc[("elapsed", "M1", date), ("A", "A")], pandas.Timedelta)
        self.assertEqual(
            pandas.Timedelta(10, unit="ns"), raw.loc[("elapsed", "M1", date), ("A", "A")]
        )
        self.assertTrue(pandas.isna(raw.loc[("elapsed", "M2", date), ("B", "B")]))
        elapsed = col.xs("elapsed", axis=1, level="METRICS")
        self.assertEqual("timedelta64[ns]", str(elapsed["A"].iloc[:, 0].dtype))

    def test_temporal_index_with_missing_date(self):
        df = pandas.DataFrame(
            {
                "date": [
                    pandas.Timestamp("2025-01-01"),
                    pandas.NaT,
                    pandas.Timestamp("2025-01-02"),
                ],
                "run": ["a", "a", "a"],
                "value": [2.0, 1.0, np.nan],
            }
        )
        cube = DataCube(df, keys=["run"], values=["value"]).load()
        view = cube.view(CubeViewDef(key_index=["date"], values=["value"]))
        self.assertIsInstance(view.index, pandas.DatetimeIndex)
        self.assertEqual([False, True], view.index.isna().tolist())

    @classmethod
    def df1(cls):
        return pandas.read_csv(io.StringIO(textwrap.dedent("""
                    date,version_python,version_transformers,model_name,model_exporter,time_load,time_latency,time_baseline,disc_ort,disc_ort2
                    2025/01/01,3.13.3,4.52.4,phi3,export,0.51,0.1,0.1,1e-5,1e-5
                    2025/01/02,3.13.3,4.52.4,phi3,export,0.62,0.11,0.11,1e-5,1e-5
                    2025/01/01,3.13.3,4.52.4,phi4,export,0.53,0.1,0.105,1e-5,1e-5
                    2025/01/01,3.12.3,4.52.4,phi4,onnx-dynamo,0.54,0.14,0.999,1e-5,1e-5
                    """)))

    @classmethod
    def cube1(cls, verbose=0):
        cube = DataCube(
            cls.df1(),
            recent=True,
            formulas={"speedup": lambda df: df["time_baseline"] / df["time_baseline"]},
        )
        return cube.load(verbose=verbose)

    @hide_stdout()
    def test_data_cube_load_df(self):
        df = self.df1()
        cube = DataCube(df)
        text = str(cube)
        self.assertIsInstance(text, str)
        cube = DataCube(
            self.df1(),
            recent=True,
            formulas={"speedup": lambda df: df["time_baseline"] / df["time_baseline"]},
        )
        cube.load(verbose=1)
        text = str(cube)
        self.assertIsInstance(text, str)
        self.assertEqual((3, df.shape[1] + 1), cube.shape)
        self.assertEqual(set(cube.columns), {*df.columns, "speedup"})

    @hide_stdout()
    def test_data_cube_load_dfdf(self):
        df = self.df1()
        cube = DataCube([df, df], recent=True)
        cube.load(verbose=1)
        self.assertEqual((3, 10), cube.shape)

    @hide_stdout()
    def test_data_cube_load_list(self):
        cube = DataCube(
            [
                dict(
                    date="1/1/2001", version_python="3.13", model_exporter="A", time_latency=5.6
                ),
                dict(
                    date="1/1/2001", version_python="3.13", model_exporter="B", time_latency=5.7
                ),
            ]
        )
        cube.load(verbose=1)
        self.assertEqual((2, 4), cube.shape)

    def test_data_cube_view_repr(self):
        v = CubeViewDef(["version.*", "model_name"], ["time_latency", "time_baseline"])
        r = repr(v)
        self.assertEqual(
            "CubeViewDef(key_index=['version.*', 'model_name'], "
            "values=['time_latency', 'time_baseline'])",
            r,
        )

    @hide_stdout()
    def test_data_cube_view(self):
        cube = self.cube1(verbose=1)
        view = cube.view(
            CubeViewDef(
                ["version.*", "model_name"],
                ["time_latency", "time_baseline"],
                ignore_columns=["date"],
            )
        )
        self.assertEqual((3, 4), view.shape)
        self.assertEqual(
            [
                ("time_baseline", "export"),
                ("time_baseline", "onnx-dynamo"),
                ("time_latency", "export"),
                ("time_latency", "onnx-dynamo"),
            ],
            list(view.columns),
        )
        self.assertEqual(
            [("3.12.3", "phi4"), ("3.13.3", "phi3"), ("3.13.3", "phi4")], list(view.index)
        )

        view = cube.view(
            CubeViewDef(
                ["version.*"],
                ["time_latency", "time_baseline"],
                order=["model_exporter"],
                ignore_columns=["date"],
            )
        )
        self.assertEqual((2, 6), view.shape)
        self.assertEqual(
            [
                ("time_baseline", "phi3", "export"),
                ("time_baseline", "phi4", "export"),
                ("time_baseline", "phi4", "onnx-dynamo"),
                ("time_latency", "phi3", "export"),
                ("time_latency", "phi4", "export"),
                ("time_latency", "phi4", "onnx-dynamo"),
            ],
            list(view.columns),
        )
        self.assertEqual(["3.12.3", "3.13.3"], list(view.index))

    def test_data_cube_view_agg(self):
        cube = self.cube1(verbose=0)
        view = cube.view(
            CubeViewDef(
                ["version.*", "model.*"],
                ["time_latency", "time_baseline"],
                key_agg=["model_name", "date"],
                ignore_columns=["version_python"],
            )
        )
        self.assertEqual((4, 1), view.shape)
        self.assertEqual(["VALUE"], list(view.columns))
        self.assertEqual(
            [
                ("export", "time_baseline"),
                ("export", "time_latency"),
                ("onnx-dynamo", "time_baseline"),
                ("onnx-dynamo", "time_latency"),
            ],
            list(view.index),
        )

    @skipif_ci_windows("too slow")
    @hide_stdout()
    def test_data_cube_excel(self):
        output = self.get_dump_file("test_data_cube_excel.xlsx")
        cube = self.cube1(verbose=0)
        cube.to_excel(
            output,
            {
                "example": CubeViewDef(
                    ["version.*", "model_name"], ["time_latency", "time_baseline"]
                ),
                "agg": CubeViewDef(
                    ["version.*", "model.*"],
                    ["time_latency", "time_baseline"],
                    key_agg=["model_name"],
                    plots=True,
                ),
            },
            verbose=1,
        )
        self.assertExists(output)
        self.clean_dump()

    @hide_stdout()
    def test_enumerate_files(self):
        df = self.df1()
        filename = self.get_dump_file("test_enumerate_files.csv")
        df.to_csv(filename, index=False)
        zip_file = self.get_dump_file("test_enumerate_files.zip")
        with zipfile.ZipFile(zip_file, "w", zipfile.ZIP_DEFLATED) as zipf:
            zipf.write(filename, os.path.basename(filename))

        dirname = os.path.dirname(filename)
        data = [os.path.join(dirname, "*.csv"), os.path.join(dirname, "*.zip")]
        sources = enumerate_files(data)
        self.assertNotEmpty(sources)
        self.assertIsInstance(sources[0], FileSource)
        # Files found by a pattern use / as a separator.
        self.assertIn(
            f"{zip_file}/{os.path.basename(filename)}".replace("\\", "/"),
            [s.name for s in sources],
        )

        cube = DataCube(data, recent=True)
        cube.load(verbose=1)
        self.assertEqual((3, 11), cube.shape)
        self.clean_dump()

    def readable_files(self, prefix):
        df = pandas.DataFrame(
            {
                "date": pandas.to_datetime(["2025-01-01", "2025-01-01", "2025-01-02"]),
                "model_name": ["A", "é,B", "A"],
                "n_ops": [3, 4, 5],
                "time_run": [0.5, np.nan, 0.75],
            }
        )
        names = {
            ext: self.get_dump_file(f"{prefix}.{ext}") for ext in ["csv", "xlsx", "db", "sqlite"]
        }
        df.to_csv(names["csv"], index=False)
        df.to_excel(names["xlsx"], index=False)
        for ext in ["db", "sqlite"]:
            if os.path.exists(names[ext]):
                os.remove(names[ext])
            con = sqlite3.connect(names[ext])
            con.execute(
                "CREATE TABLE logs "
                "(date TIMESTAMP, model_name TEXT, n_ops INTEGER, time_run REAL)"
            )
            con.executemany(
                "INSERT INTO logs VALUES (?, ?, ?, ?)",
                [
                    ("2025-01-01 00:00:00", "A", 3, 0.5),
                    ("2025-01-01 00:00:00", "é,B", 4, None),
                    ("2025-01-02 00:00:00", "A", 5, 0.75),
                ],
            )
            con.commit()
            con.close()
        return df, names

    def test_open_table_formats(self):
        df, names = self.readable_files("test_open_table_formats")
        zip_file = self.get_dump_file("test_open_table_formats.zip")
        with zipfile.ZipFile(zip_file, "w", zipfile.ZIP_DEFLATED) as zipf:
            for name in names.values():
                zipf.write(name, os.path.basename(name))
        # The csv reader does not infer dates.
        for ext, name in names.items():
            for data, include in [(name, []), (zip_file, [os.path.basename(name)])]:
                with self.subTest(ext=ext, data=data):
                    table = read_files(data, include=include, source_column="RAWFILENAME")
                    got = table_to_dataframe(table).drop(columns="RAWFILENAME")
                    got["date"] = pandas.to_datetime(got["date"]).astype("datetime64[ns]")
                    pandas.testing.assert_frame_equal(
                        df.astype({"date": "datetime64[ns]"}), got, check_dtype=False
                    )
        self.assertEqual(5, len(enumerate_files([names["db"], zip_file])))
        for data in [names["xlsx"], names["sqlite"]]:
            table = read_files(data, source_column="RAWFILENAME")
            self.assertEqual((3, 5), table_to_dataframe(table).shape)
            cube = DataCube([data], keys=["model_name"], values=["time_.*", "n_.*"]).load()
            self.assertEqual(
                [0.5, 0.75], cube.data.query("model_name == 'A'")["time_run"].tolist()
            )
        # The same rows found in every file.
        cube = DataCube(zip_file, keys=["model_name"], values=["time_.*", "n_.*"], recent=True)
        self.assertEqual(2, cube.load().shape[0])
        self.clean_dump()

    def test_open_table_parquet(self):
        data = os.path.join(os.path.dirname(__file__), "..", "data")
        if not os.path.exists(data):
            raise unittest.SkipTest("the data files are not available")
        name = os.path.join(data, "pyarrow_reference.parquet")
        df = table_to_dataframe(read_files(name, source_column="RAWFILENAME"))
        self.assertEqual(
            ["id", "score", "name", "date", "elapsed", "RAWFILENAME"], df.columns.tolist()
        )
        self.assertEqual("datetime64[ns]", str(df["date"].dtype))
        self.assertEqual("timedelta64[ns]", str(df["elapsed"].dtype))
        self.assertEqual(["name", "id"], read_parquet(name, columns=["name", "id"]).names)
        with open(name, "rb") as f:
            content = f.read()
        self.assertEqual(4, read_parquet_bytes(content).num_rows)
        self.assertRaise(lambda: read_parquet_bytes(content[:-1]), ValueError)
        self.assertRaise(
            lambda: read_parquet(os.path.join(data, "pyarrow_brotli.parquet")), ValueError
        )

    def mixed_files(self, prefix):
        """A csv file, a workbook with two sheets, a zip archive with a csv file,
        a nested archive and a text file."""
        names = {ext: self.get_dump_file(f"{prefix}.{ext}") for ext in ["csv", "xlsx", "zip"]}
        pandas.DataFrame(
            {"date": ["2025-01-01", "2025-01-01"], "model_name": ["A", "B"], "time_run": [1, 2]}
        ).to_csv(names["csv"], index=False)
        with pandas.ExcelWriter(names["xlsx"]) as writer:
            pandas.DataFrame(
                {"date": ["2025-01-01"], "model_name": ["C"], "time_run": [3.5]}
            ).to_excel(writer, sheet_name="first", index=False)
            pandas.DataFrame(
                {"date": ["2025-01-01"], "model_name": ["D"], "time_other": [4]}
            ).to_excel(writer, sheet_name="second", index=False)
        inner = io.BytesIO()
        with zipfile.ZipFile(inner, "w") as zipf:
            zipf.writestr("deep/e.csv", "date,model_name,time_run\n2025-01-01,E,5\n")
        with zipfile.ZipFile(names["zip"], "w", zipfile.ZIP_DEFLATED) as zipf:
            zipf.writestr("sub/f.csv", "date,model_name,time_run\n2025-01-01,F,6\n")
            zipf.writestr("inner.zip", inner.getvalue())
            zipf.writestr("README.txt", "not read")
        return names

    def test_read_files_mixed(self):
        import pathlib

        names = self.mixed_files("test_read_files_mixed")
        paths = [pathlib.Path(names["csv"]), names["xlsx"], names["zip"]]
        self.assertEqual(["first", "second"], excel_sheets(names["xlsx"]))
        self.assertEqual(
            [
                names["csv"],
                names["xlsx"],
                f"{names['zip']}/sub/f.csv",
                f"{names['zip']}/inner.zip/deep/e.csv",
            ],
            [s.name for s in enumerate_files(paths)],
        )
        self.assertEqual(4, len(read_tables(paths)))
        self.assertEqual(5, len(read_tables(paths, all_sheets=True)))
        table = read_files(
            paths,
            all_sheets=True,
            source_column="src",
            file_column="file",
            entry_column="entry",
            sheet_column="sheet",
        )
        df = table_to_dataframe(table)
        self.assertEqual(
            ["date", "model_name", "time_run", "src", "file", "entry", "sheet", "time_other"],
            df.columns.tolist(),
        )
        self.assertEqual(["A", "B", "C", "D", "F", "E"], df["model_name"].tolist())
        # Integers and floats are converted into a common type.
        self.assertEqual("float64", str(df["time_run"].dtype))
        self.assertEqual([1, 2, 3.5, -1, 6, 5], df["time_run"].fillna(-1).tolist())
        self.assertEqual(["", "", "first", "second", "", ""], df["sheet"].fillna("").tolist())
        self.assertEqual("inner.zip/deep/e.csv", df["entry"].tolist()[-1])
        self.assertEqual(names["zip"], df["file"].tolist()[-1])
        self.assertEqual(
            ["F", "E"],
            table_to_dataframe(read_files(names["zip"], exclude=["README*"]))[
                "model_name"
            ].tolist(),
        )
        self.assertEqual(
            ["E"],
            table_to_dataframe(read_files(names["zip"], include=["e.csv"]))[
                "model_name"
            ].tolist(),
        )
        self.assertRaise(lambda: read_files(names["zip"], include=["*.none"]), ValueError)
        self.assertRaise(lambda: read_files(names["csv"] + ".none"), ValueError)
        self.assertRaise(lambda: read_files(self.get_dump_file("*.none")), ValueError)
        cube = DataCube.from_files(paths, keys=["model_name"], values=["time_run"]).load()
        self.assertEqual(5, cube.shape[0])
        self.clean_dump()

    def test_read_files_sqlite_wal(self):
        name = self.get_dump_file("test_read_files_sqlite_wal.db")
        if os.path.exists(name):
            os.remove(name)
        con = sqlite3.connect(name)
        try:
            con.execute("PRAGMA journal_mode=WAL")
            con.execute("PRAGMA wal_autocheckpoint=0")
            con.execute("CREATE TABLE logs (x INTEGER)")
            con.execute("INSERT INTO logs VALUES (1)")
            con.commit()
            con.execute("PRAGMA wal_checkpoint(TRUNCATE)")
            con.execute("INSERT INTO logs VALUES (2)")
            con.commit()
            # The second row is only in the WAL file.
            self.assertEqual([1, 2], table_to_dataframe(read_files(name))["x"].tolist())
        finally:
            con.close()
        self.clean_dump()

    def test_from_files_fill_missing(self):
        a = self.get_dump_file("test_from_files_fill_missing_a.csv")
        b = self.get_dump_file("test_from_files_fill_missing_b.csv")
        with open(a, "w") as f:
            f.write("date,model_name,time_run,version\n2025-01-01,A,1,v1\n")
        with open(b, "w") as f:
            f.write("date,model_name,time_run\n2025-01-02,B,2\n")
        for cube in [
            DataCube.from_files(
                [a, b],
                keys=["model_name", "version"],
                values=["time_run"],
                fill_missing=[("version", "v0")],
            ),
            DataCube(
                [a, b],
                keys=["model_name", "version"],
                values=["time_run"],
                fill_missing=[("version", "v0")],
            ),
        ]:
            data = cube.load().data.sort_values("model_name")
            self.assertEqual(["v1", "v0"], data["version"].tolist())
        self.clean_dump()

    def test_read_files_progress(self):
        names = self.mixed_files("test_read_files_progress")
        paths = [names["csv"], names["xlsx"], names["zip"]]
        events = []
        table = read_files(paths, progress=lambda p: events.append((p.step, p.index, p)))
        steps = [e[0] for e in events]
        self.assertEqual([ReadStep.Enumerate] * 5 + [ReadStep.Read] * 4, steps[:9])
        self.assertEqual([ReadStep.Concat] * table.num_columns, steps[9:])
        # inner.zip is notified before it is opened, index is unchanged.
        enums = [e[2] for e in events if e[0] == ReadStep.Enumerate]
        self.assertEqual([1, 2, 3, 3, 4], [p.index for p in enums])
        self.assertEqual("inner.zip", enums[3].entry)
        reads = [e[2] for e in events if e[0] == ReadStep.Read]
        self.assertEqual([1, 2, 3, 4], [p.index for p in reads])
        self.assertEqual({4}, {p.total for p in reads})
        self.assertEqual(reads[-1].total_bytes, reads[-1].bytes)
        self.assertEqual("first", reads[1].sheet)
        self.assertEqual("inner.zip/deep/e.csv", reads[-1].entry)
        self.assertIn("ReadProgress(step=Read", repr(reads[0]))
        concats = [e[1] for e in events if e[0] == ReadStep.Concat]
        self.assertEqual(list(range(1, table.num_columns + 1)), concats)

        calls = []

        def cancel(p):
            calls.append(p.step)
            return p.step != ReadStep.Read

        self.assertRaise(lambda: read_files(paths, progress=cancel), ReadCancelled)
        self.assertEqual(ReadStep.Read, calls[-1])
        self.assertEqual(1, calls.count(ReadStep.Read))

        def error(p):
            raise ZeroDivisionError("stop")

        self.assertRaise(lambda: read_files(paths, progress=error), ZeroDivisionError)
        self.assertRaise(
            lambda: concat_tables(read_tables(paths), progress=lambda p: False), ReadCancelled
        )
        events = []
        cube = DataCube.from_files(
            paths, keys=["model_name"], values=["time_run"], progress=events.append
        )
        self.assertEqual(5, cube.load().shape[0])
        self.assertEqual(4, sum(p.step == ReadStep.Read for p in events))
        self.clean_dump()

    def test_readers_arguments(self):
        _, names = self.readable_files("test_readers_arguments")
        self.assertEqual(3, read_excel(names["xlsx"], sheet="Sheet1").num_rows)
        self.assertRaise(lambda: read_excel(names["xlsx"], sheet="none"), ValueError)
        table = read_sqlite(names["db"], "SELECT SUM(n_ops) AS total FROM logs")
        self.assertEqual({"total": [12]}, table_to_dataframe(table).to_dict(orient="list"))
        self.assertRaise(lambda: read_sqlite(names["db"], "DELETE FROM logs"), ValueError)
        self.assertRaise(lambda: read_sqlite(names["db"] + ".none"), ValueError)
        name = self.get_dump_file("test_readers_arguments_latin1.csv")
        with open(name, "wb") as f:
            f.write("day;id;nom\n2025-01-02;007;'é;è'\n".encode("latin-1"))
        table = read_csv(
            name,
            separator=";",
            quote="'",
            encoding="latin-1",
            column_types={"id": ColumnType.String},
            date_columns=["day"],
        )
        self.assertEqual(
            {"day": [pandas.Timestamp("2025-01-02")], "id": ["007"], "nom": ["é;è"]},
            table_to_dataframe(table).to_dict(orient="list"),
        )
        self.clean_dump()

    def test_duplicate(self):
        df = pandas.DataFrame(
            [
                dict(date="2025/01/01", time_engine=0.5, model_name="A", version_engine="0.5"),
                dict(date="2025/01/01", time_engine=0.5, model_name="A", version_engine="0.5"),
            ]
        )
        cube = DataCube(df)
        self.assertRaise(lambda: cube.load(), ValueError)
        DataCube(df, recent=True).load()

    def test_historical(self):
        # case 1
        df = pandas.DataFrame(
            [
                dict(date="2025/01/01", time_p=0.51, exporter="E1", m_name="A", m_cls="CA"),
                dict(date="2025/01/02", time_p=0.62, exporter="E1", m_name="A", m_cls="CA"),
                dict(date="2025/01/01", time_p=0.53, exporter="E2", m_name="A", m_cls="CA"),
                dict(date="2025/01/02", time_p=0.64, exporter="E2", m_name="A", m_cls="CA"),
                dict(date="2025/01/01", time_p=0.55, exporter="E2", m_name="B", m_cls="CA"),
                dict(date="2025/01/02", time_p=0.66, exporter="E2", m_name="B", m_cls="CA"),
            ]
        )
        cube = DataCube(df, keys=["^m_*", "exporter"]).load()
        view, view_def = cube.view(CubeViewDef(["^m_.*"], ["^time_.*"]), return_view_def=True)
        self.assertEqual("CubeViewDef(key_index=['^m_.*'], values=['^time_.*'])", repr(view_def))
        self.assertEqual(["METRICS", "exporter", "date"], view.columns.names)
        got = view.values.ravel()
        self.assertEqual(
            sorted([0.51, 0.62, 0.53, 0.64, -1, -1, 0.55, 0.66]),
            sorted(np.where(np.isnan(got), -1, got).tolist()),
        )

        # case 2
        df = pandas.DataFrame(
            [
                dict(date="2025/01/02", time_p=0.62, exporter="E1", m_name="A", m_cls="CA"),
                dict(date="2025/01/02", time_p=0.64, exporter="E2", m_name="A", m_cls="CA"),
                dict(date="2025/01/01", time_p=0.51, exporter="E1", m_name="B", m_cls="CA"),
                dict(date="2025/01/02", time_p=0.66, exporter="E2", m_name="B", m_cls="CA"),
            ]
        )
        cube = DataCube(df, keys=["^m_*", "exporter"]).load()
        view, view_def = cube.view(CubeViewDef(["^m_.*"], ["^time_.*"]), return_view_def=True)
        self.assertEqual((2, 3), view.shape)
        self.assertEqual(["METRICS", "exporter", "date"], view.columns.names)

    def test_group_columns(self):
        val = [
            "eager/export-nostrict/none",
            "eager/inductor/none",
            "eager/modelbuilder/none",
            "eager/olive-exporter/ir",
            "eager/olive-exporter/none",
            "eager/torch_script/default",
            "eager/torch_script/none",
            "sdpa/export-nostrict/none",
            "sdpa/olive-exporter/ir",
            "sdpa/olive-exporter/none",
        ]
        spl = CubePlot.group_columns(val, depth=1)
        expected = [
            [
                "eager/export-nostrict/none",
                "eager/inductor/none",
                "eager/modelbuilder/none",
                "eager/olive-exporter/ir",
                "eager/olive-exporter/none",
                "eager/torch_script/default",
                "eager/torch_script/none",
            ],
            ["sdpa/export-nostrict/none", "sdpa/olive-exporter/ir", "sdpa/olive-exporter/none"],
        ]
        self.assertEqual(expected, spl)

        val = [
            "eager/custom/default",
            "eager/custom/default+onnxruntime",
            "eager/custom/none",
            "eager/export-nostrict/none",
            "eager/inductor/none",
            "eager/modelbuilder/none",
            "eager/olive-exporter/ir",
            "eager/olive-exporter/none",
            "eager/onnx_dynamo-fallback/ir",
            "eager/onnx_dynamo-fallback/none",
            "eager/onnx_dynamo-fallback/os_ort",
            "eager/onnx_dynamo/ir",
            "eager/onnx_dynamo/none",
            "eager/onnx_dynamo/os_ort",
            "eager/torch_script/default",
            "eager/torch_script/none",
            "sdpa/custom/default",
            "sdpa/custom/default+onnxruntime",
            "sdpa/custom/none",
            "sdpa/export-nostrict/none",
            "sdpa/olive-exporter/ir",
            "sdpa/olive-exporter/none",
            "sdpa/onnx_dynamo/ir",
            "sdpa/onnx_dynamo/none",
            "sdpa/onnx_dynamo/os_ort",
        ]
        spl = CubePlot.group_columns(val)
        expected = [
            [
                "eager/export-nostrict/none",
                "eager/inductor/none",
                "eager/modelbuilder/none",
                "eager/olive-exporter/ir",
                "eager/olive-exporter/none",
                "eager/torch_script/default",
                "eager/torch_script/none",
            ],
            ["sdpa/export-nostrict/none", "sdpa/olive-exporter/ir", "sdpa/olive-exporter/none"],
            ["eager/custom/default", "eager/custom/default+onnxruntime", "eager/custom/none"],
            ["eager/onnx_dynamo/ir", "eager/onnx_dynamo/none", "eager/onnx_dynamo/os_ort"],
            [
                "eager/onnx_dynamo-fallback/ir",
                "eager/onnx_dynamo-fallback/none",
                "eager/onnx_dynamo-fallback/os_ort",
            ],
            ["sdpa/custom/default", "sdpa/custom/default+onnxruntime", "sdpa/custom/none"],
            ["sdpa/onnx_dynamo/ir", "sdpa/onnx_dynamo/none", "sdpa/onnx_dynamo/os_ort"],
        ]
        self.assertEqual(expected, spl)

    @hide_stdout()
    def test_filter_data(self):
        df = self.df1()
        df2 = filter_data(df, "", "", verbose=1)
        self.assertEqualDataFrame(df, df2)
        df2 = filter_data(df, "model_exporter:onnx-dynamo;T", "", verbose=1)
        self.assertEqualDataFrame(df[df.model_exporter == "onnx-dynamo"], df2)
        df2 = filter_data(df, "", "model_exporter:onnx-dynamo;T", verbose=1)
        self.assertEqualDataFrame(df[df.model_exporter != "onnx-dynamo"], df2)

    def test_mann_kendall(self):
        test = mann_kendall(list(range(5)))
        self.assertEqual((np.float64(1.0), np.float64(2.2045407685048604)), test)
        test = mann_kendall(list(range(3)))
        self.assertEqual((np.float64(1), np.float64(1.044465935734187)), test)
        test = mann_kendall(list(range(5, 0, -1)))
        self.assertEqual((np.float64(-1.0), np.float64(-2.2045407685048604)), test)

    def test_breaking_last_point(self):
        test = breaking_last_point([1, 1, 1, 2])
        self.assertEqual((1, np.float64(1.0)), test)
        test = breaking_last_point([1, 1, 1.1, 2])
        self.assertEqual((np.float64(1.0), np.float64(20.50609665440986)), test)
        test = breaking_last_point([-1, -1, -1.1, -2])
        self.assertEqual((np.float64(-1.0), np.float64(-20.50609665440986)), test)
        test = breaking_last_point([1, 1, 1.1, 1])
        self.assertEqual((np.float64(0.0), np.float64(-0.7071067811865491)), test)

    def test_historical_cube_time(self):
        # case 1
        df = pandas.DataFrame(
            [
                dict(date="2025/01/01", time_p=0.51, exporter="E1", m_name="A", m_cls="CA"),
                dict(date="2025/01/02", time_p=0.62, exporter="E1", m_name="A", m_cls="CA"),
                dict(date="2025/01/03", time_p=0.62, exporter="E1", m_name="A", m_cls="CA"),
                dict(date="2025/01/01", time_p=0.51, exporter="E2", m_name="A", m_cls="CA"),
                dict(date="2025/01/02", time_p=0.62, exporter="E2", m_name="A", m_cls="CA"),
                dict(date="2025/01/03", time_p=0.50, exporter="E2", m_name="A", m_cls="CA"),
            ]
        )
        cube = DataCube(df, keys=["^m_*", "exporter"], time="date").load()
        cube_time = cube.cube_time(threshold=1.1)
        v = cube_time.data["time_p"].tolist()
        self.assertEqual([0, -1], v)

    def test_historical_cube_time_duration(self):
        df = pandas.DataFrame(
            {
                "date": pandas.date_range("2025-01-01", periods=4),
                "run": ["x"] * 4,
                "elapsed": np.array([1, 1, 2, 2], dtype="timedelta64[ns]"),
            }
        )
        cube = DataCube(df.iloc[:3], keys=["run"], values=["elapsed"], time="date").load()
        self.assertEqual([1], cube.cube_time().data["elapsed"].tolist())

        df["elapsed"] = np.array([1, np.iinfo(np.int64).min, 1, 2], dtype="timedelta64[ns]")
        df.loc[1, "elapsed"] = pandas.NaT
        cube = DataCube(df, keys=["run"], values=["elapsed"], time="date").load()
        self.assertEqual([0], cube.cube_time().data["elapsed"].tolist())

    @hide_stdout()
    def test_historical_cube_time_mask(self):
        output = self.get_dump_file("test_historical_cube_time_mask.xlsx")
        df = pandas.DataFrame(
            [
                dict(date="2025/01/01", time_p=0.51, exporter="E1", m_name="A", m_cls="CA"),
                dict(date="2025/01/02", time_p=0.62, exporter="E1", m_name="A", m_cls="CA"),
                dict(date="2025/01/03", time_p=0.62, exporter="E1", m_name="A", m_cls="CA"),
                dict(date="2025/01/01", time_p=0.51, exporter="E2", m_name="A", m_cls="CA"),
                dict(date="2025/01/02", time_p=0.62, exporter="E2", m_name="A", m_cls="CA"),
                dict(date="2025/01/03", time_p=0.50, exporter="E2", m_name="A", m_cls="CA"),
                dict(date="2025/01/01", time_p=0.71, exporter="E2", m_name="B", m_cls="CA"),
                dict(date="2025/01/02", time_p=0.72, exporter="E2", m_name="B", m_cls="CA"),
                dict(date="2025/01/03", time_p=0.70, exporter="E2", m_name="B", m_cls="CA"),
            ]
        )
        cube = DataCube(df, keys=["^m_*", "exporter"], time="date").load()
        cube.to_excel(output, views=["time_p"], time_mask=True, verbose=1)
        self.clean_dump()

    def test_cube_sbs_no_time(self):
        df = pandas.DataFrame(
            [
                dict(
                    date="2025/01/01",
                    time_p=0.51,
                    exporter="E1",
                    opt="O",
                    perf=3.7,
                    m_name="A",
                    m_cls="CA",
                ),
                dict(
                    date="2025/01/01",
                    time_p=0.51,
                    perf=3.4,
                    exporter="E2",
                    opt="O",
                    m_name="A",
                    m_cls="CA",
                ),
                dict(
                    date="2025/01/01",
                    time_p=0.71,
                    perf=3.5,
                    exporter="E2",
                    opt="O",
                    m_name="B",
                    m_cls="CA",
                ),
                dict(
                    date="2025/01/01",
                    time_p=0.71,
                    perf=3.6,
                    exporter="E2",
                    opt="K",
                    m_name="B",
                    m_cls="CA",
                ),
            ]
        )
        cube = DataCube(
            df, keys=["^m_*", "exporter", "opt"], values=["time_p", "perf"], time="date"
        ).load()
        sbs, sbs_agg, _ = cube.sbs(
            dict(CFA=dict(exporter="E1", opt="O"), CFB=dict(exporter="E2", opt="O"))
        )
        self.assertEqual(sbs.shape, (4, 11))
        self.assertEqual(sbs.index.names, ["METRICS", "m_name", "date"])
        self.assertEqual(sorted(sbs.columns.names), ["CONF", "exporter"])
        self.assertEqual(sbs_agg.shape, (2, 11))
        self.assertEqual(sbs_agg.index.names, ["date", "METRICS"])
        self.assertEqual(sorted(sbs_agg.columns.names), ["CONF", "exporter"])
        output = self.get_dump_file("test_cube_sbs_no_time.xlsx")
        cube.to_excel(
            output,
            views=["time_p"],
            time_mask=True,
            verbose=0,
            sbs=dict(CFA=dict(exporter="E1", opt="O"), CFB=dict(exporter="E2", opt="O")),
        )
        self.clean_dump()

    def test_cube_sbs_with_time(self):
        df = pandas.DataFrame(
            [
                dict(
                    date="2025/01/01",
                    time_p=0.51,
                    exporter="E1",
                    opt="O",
                    perf=3.7,
                    m_name="A",
                    m_cls="CA",
                ),
                dict(
                    date="2025/01/01",
                    time_p=0.51,
                    perf=3.4,
                    exporter="E2",
                    opt="O",
                    m_name="A",
                    m_cls="CA",
                ),
                dict(
                    date="2025/01/01",
                    time_p=0.71,
                    perf=3.5,
                    exporter="E2",
                    opt="O",
                    m_name="B",
                    m_cls="CA",
                ),
                dict(
                    date="2025/01/01",
                    time_p=0.71,
                    perf=3.6,
                    exporter="E2",
                    opt="K",
                    m_name="B",
                    m_cls="CA",
                ),
                dict(
                    date="2025/01/02",
                    time_p=0.51,
                    exporter="E1",
                    opt="O",
                    perf=3.7,
                    m_name="A",
                    m_cls="CA",
                ),
                dict(
                    date="2025/01/02",
                    time_p=0.51,
                    perf=3.4,
                    exporter="E2",
                    opt="O",
                    m_name="A",
                    m_cls="CA",
                ),
                dict(
                    date="2025/01/02",
                    time_p=0.71,
                    perf=3.5,
                    exporter="E2",
                    opt="O",
                    m_name="B",
                    m_cls="CA",
                ),
                dict(
                    date="2025/01/02",
                    time_p=0.71,
                    perf=3.6,
                    exporter="E2",
                    opt="K",
                    m_name="B",
                    m_cls="CA",
                ),
            ]
        )
        cube = DataCube(
            df, keys=["^m_*", "exporter", "opt"], values=["time_p", "perf"], time="date"
        ).load()
        sbs, sbs_agg, _ = cube.sbs(
            dict(CFA=dict(exporter="E1", opt="O"), CFB=dict(exporter="E2", opt="O"))
        )
        self.assertEqual(sbs.shape, (8, 11))
        self.assertEqual(sbs.index.names, ["METRICS", "m_name", "date"])
        self.assertEqual(sorted(sbs.columns.names), ["CONF", "exporter"])
        self.assertEqual(sbs_agg.shape, (4, 11))
        self.assertEqual(sbs_agg.index.names, ["date", "METRICS"])
        self.assertEqual(sorted(sbs_agg.columns.names), ["CONF", "exporter"])

    def test_fix_non_consistent_historical_data_no_change(self):
        # no change
        df = pandas.DataFrame(
            [
                dict(date="2025/01/01", time_p=0.51, exporter="E1", model_s="O", model="M"),
                dict(date="2025/01/02", time_p=0.51, exporter="E1", model_s="O", model="M"),
                dict(date="2025/01/03", time_p=0.53, exporter="E1", model_s="O", model="M"),
            ]
        )
        cube = DataCube(
            df, keys=["^model*", "exporter", "opt"], values=["time_p"], time="date"
        ).load()
        view, _view_def = cube.view(CubeViewDef(["^model.*"], ["^time_.*"]), return_view_def=True)
        expected = {
            ("time_p", pandas.Timestamp("2025-01-01 00:00:00")): {"ALL": 0.51},
            ("time_p", pandas.Timestamp("2025-01-02 00:00:00")): {"ALL": 0.51},
            ("time_p", pandas.Timestamp("2025-01-03 00:00:00")): {"ALL": 0.53},
        }
        self.assertEqual(expected, view.to_dict())

        # no change
        df = pandas.DataFrame(
            [
                dict(date="2025/01/01", time_p=0.51, exporter="E1", model_s="O", model="M"),
                dict(date="2025/01/02", time_p=0.51, exporter="E1", model_s="O", model="M"),
                dict(date="2025/01/03", time_p=0.53, exporter="E1", model_s="O", model="M"),
            ]
        )
        cube = DataCube(
            df, keys=["^model*", "exporter", "opt"], values=["time_p"], time="date"
        ).load()
        view, _view_def = cube.view(
            CubeViewDef(["^model.*"], ["^time_.*"], fix_aggregation_change=["model_s"]),
            return_view_def=True,
        )
        self.assertEqual(expected, view.to_dict())

    def test_fix_non_consistent_historical_data_mixed_values1(self):
        df = pandas.DataFrame(
            [
                dict(date="2025/01/01", time_p=0.51, exporter="E1", model_s="O", model="M"),
                dict(date="2025/01/02", time_p=0.51, exporter="E1", model_s="O", model="M"),
                dict(date="2025/01/03", time_p=0.53, exporter="E1", model_s="A", model="M"),
            ]
        )
        cube = DataCube(
            df, keys=["^model*", "exporter", "opt"], values=["time_p"], time="date"
        ).load()
        view, _view_def = cube.view(
            CubeViewDef(["^model.*"], ["^time_.*"], fix_aggregation_change=["model_s"]),
            return_view_def=True,
        )
        raw = view.to_dict()
        self.assertEqual(
            {
                ("time_p", pandas.Timestamp("2025-01-01 00:00:00")): {"A-O": 0.51},
                ("time_p", pandas.Timestamp("2025-01-02 00:00:00")): {"A-O": 0.51},
                ("time_p", pandas.Timestamp("2025-01-03 00:00:00")): {"A-O": 0.53},
            },
            raw,
        )

    def test_fix_non_consistent_historical_data_mixed_values2(self):
        df = pandas.DataFrame(
            [
                dict(date="2025/01/01", time_p=0.51, exporter="E1", model_s="O", model="M"),
                dict(date="2025/01/02", time_p=0.51, exporter="E1", model_s="O", model="M"),
                dict(date="2025/01/03", time_p=0.53, exporter="E1", model_s="A", model="M"),
            ]
        )
        cube = DataCube(
            df, keys=["^model*", "exporter", "opt"], values=["time_p"], time="date"
        ).load()
        view, _view_def = cube.view(
            CubeViewDef(["^model.*"], ["^time_.*"], fix_aggregation_change=["model_s"]),
            return_view_def=True,
        )
        raw = view.to_dict()
        self.assertEqual(
            {
                ("time_p", pandas.Timestamp("2025-01-01 00:00:00")): {"A-O": 0.51},
                ("time_p", pandas.Timestamp("2025-01-02 00:00:00")): {"A-O": 0.51},
                ("time_p", pandas.Timestamp("2025-01-03 00:00:00")): {"A-O": 0.53},
            },
            raw,
        )

    def test_fix_non_consistent_historical_data_mixed_nan(self):
        df = pandas.DataFrame(
            [
                dict(date="2025/01/01", time_p=0.51, exporter="E1", model_s="O", model="M"),
                dict(date="2025/01/02", time_p=0.51, exporter="E1", model_s="O", model="M"),
                dict(date="2025/01/03", time_p=0.53, exporter="E1", model="M"),
            ]
        )
        cube = DataCube(
            df, keys=["^model*", "exporter", "opt"], values=["time_p"], time="date"
        ).load()
        view, _view_def = cube.view(
            CubeViewDef(["^model.*"], ["^time_.*"], fix_aggregation_change=["model_s"]),
            return_view_def=True,
        )
        raw = view.to_dict()
        self.assertEqual(
            {
                ("time_p", pandas.Timestamp("2025-01-01 00:00:00")): {"O": 0.51},
                ("time_p", pandas.Timestamp("2025-01-02 00:00:00")): {"O": 0.51},
                ("time_p", pandas.Timestamp("2025-01-03 00:00:00")): {"O": 0.53},
            },
            raw,
        )

    def test_fix_non_consistent_historical_data_nan(self):
        df = pandas.DataFrame(
            [
                dict(date="2025/01/01", time_p=0.51, exporter="E1", model_s="O", model="M"),
                dict(date="2025/01/02", time_p=0.51, exporter="E1", model_s="O", model="M"),
                dict(date="2025/01/03", time_p=0.53, exporter="E1", model_s="A", model="M"),
                dict(date="2025/01/01", time_p=0.51, exporter="E2", model="M"),
                dict(date="2025/01/02", time_p=0.51, exporter="E2", model="M"),
                dict(date="2025/01/03", time_p=0.53, exporter="E2", model="M"),
            ]
        )
        cube = DataCube(
            df, keys=["^model*", "exporter", "opt"], values=["time_p"], time="date"
        ).load()
        view, _view_def = cube.view(
            CubeViewDef(["^model.*"], ["^time_.*"], fix_aggregation_change=["model_s"]),
            return_view_def=True,
        )
        raw = view.reset_index(drop=True).fillna("NAN").to_dict(orient="list")
        self.assertEqual(
            {
                ("time_p", "E1", pandas.Timestamp("2025-01-01 00:00:00")): ["NAN", 0.51],
                ("time_p", "E1", pandas.Timestamp("2025-01-02 00:00:00")): ["NAN", 0.51],
                ("time_p", "E1", pandas.Timestamp("2025-01-03 00:00:00")): ["NAN", 0.53],
                ("time_p", "E2", pandas.Timestamp("2025-01-01 00:00:00")): [0.51, "NAN"],
                ("time_p", "E2", pandas.Timestamp("2025-01-02 00:00:00")): [0.51, "NAN"],
                ("time_p", "E2", pandas.Timestamp("2025-01-03 00:00:00")): [0.53, "NAN"],
            },
            raw,
        )

    def test_agg_callable_and_multi(self):
        cube = self.cube1()
        view = cube.view(
            CubeViewDef(
                ["model_exporter"],
                ["time_latency", "time_baseline"],
                key_agg=["model_name", "date"],
                ignore_columns=["version_python"],
                agg_args=lambda c: "max" if c == "time_latency" else "mean",
                agg_multi={"n": lambda df: float(df.shape[0])},
            )
        )
        self.assertEqual(["model_exporter", "METRICS"], list(view.index.names))
        got = view["VALUE"].to_dict()
        self.assertAlmostEqual(0.11, got[("export", "time_latency")])
        self.assertAlmostEqual((0.11 + 0.105) / 2, got[("export", "time_baseline")])
        self.assertEqual(2.0, got[("export", "n")])
        self.assertEqual(1.0, got[("onnx-dynamo", "n")])

    def test_formulas_in_order(self):
        cube = DataCube(
            self.df1(),
            recent=True,
            formulas={
                "speedup": lambda df: df["time_baseline"] / df["time_latency"],
                "speedup2": lambda df: df["speedup"] * 2,
            },
        ).load()
        self.assertIn("speedup2", cube.values)
        self.assertEqual((cube.data["speedup"] * 2).tolist(), cube.data["speedup2"].tolist())

    def test_describe_and_no_index(self):
        cube = self.cube1()
        desc = cube.describe()
        self.assertEqual("time", desc.loc["date", "kind"])
        self.assertEqual("keys", desc.loc["model_name", "kind"])
        self.assertEqual("values", desc.loc["time_latency", "kind"])
        self.assertEqual("float64", desc.loc["time_latency", "dtype"])
        view = cube.view(CubeViewDef(["model_name"], ["time_latency"], no_index=True))
        self.assertEqual(list(range(view.shape[0])), list(view.index))
        self.assertIn("model_name", [c[0] for c in view.columns])

    def test_load_files_and_types(self):
        df = self.df1()
        df["n_int"] = [1, 2, 3, 4]
        df["flag"] = [True, False, True, False]
        cube = DataCube(df, values=["time_.*", "n_int"]).load()
        data = cube.data
        self.assertEqual("int64", str(data["n_int"].dtype))
        self.assertEqual("datetime64[ns]", str(data["date"].dtype))
        self.assertFalse(pandas.api.types.is_numeric_dtype(data["model_name"]))
        self.assertEqual(["disc_ort", "disc_ort2", "flag"], sorted(cube.dropped))


if __name__ == "__main__":
    unittest.main(verbosity=2)
