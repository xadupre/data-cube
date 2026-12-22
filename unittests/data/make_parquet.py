"""
Writes the Parquet files read by the unit tests, only needed to change them:
``pip install pyarrow duckdb pyspark && python make_parquet.py``.
"""

import datetime
import decimal
import glob
import os
import shutil
import tempfile
import uuid

import duckdb
import pyarrow as pa
import pyarrow.parquet as pq

HERE = os.path.dirname(os.path.abspath(__file__))

IDS = [1, None, 9007199254740993, -4]
SCORES = [0.5, 1.25, None, -3.0]
NAMES = ["a", 'é,"q"', None, "a"]
DATES = [
    datetime.datetime(2025, 1, 2, 3, 4, 5, 678000),
    None,
    datetime.datetime(1969, 12, 31, 23, 59, 59),
    datetime.datetime(2025, 1, 2),
]
ELAPSED = [
    datetime.timedelta(days=1, hours=2, seconds=3, milliseconds=500),
    datetime.timedelta(0),
    None,
    datetime.timedelta(minutes=90),
]


def path(name):
    return os.path.join(HERE, name)


def reference():
    return pa.table(
        {
            "id": pa.array(IDS, pa.int64()),
            "score": pa.array(SCORES, pa.float64()),
            "name": pa.array(NAMES, pa.string()),
            "date": pa.array(DATES, pa.timestamp("us")),
            "elapsed": pa.array(ELAPSED, pa.duration("ms")),
        }
    )


def write_pyarrow():
    pq.write_table(reference(), path("pyarrow_reference.parquet"), compression="snappy")
    types = pa.table(
        {
            "bool": pa.array([True, None, False] * 7, pa.bool_()),
            "int8": pa.array([-1, None, 127] * 7, pa.int8()),
            "uint8": pa.array([255, None, 0] * 7, pa.uint8()),
            "int16": pa.array([-300, None, 300] * 7, pa.int16()),
            "uint16": pa.array([65535, None, 0] * 7, pa.uint16()),
            "int32": pa.array([-70000, None, 70000] * 7, pa.int32()),
            "uint32": pa.array([4294967295, None, 0] * 7, pa.uint32()),
            "uint64": pa.array([18446744073709551615, None, 0] * 7, pa.uint64()),
            "float": pa.array([0.5, None, -2.0] * 7, pa.float32()),
            "half": pa.array([0.5, None, -2.0] * 7, pa.float16()),
            "day": pa.array([datetime.date(2024, 2, 29), None, datetime.date(1960, 1, 1)] * 7),
            "time": pa.array([datetime.time(1, 2, 3, 4), None, datetime.time(0)] * 7),
            "ms": pa.array([1500, None, -1] * 7, pa.timestamp("ms")),
            "ns": pa.array([1500, None, -1] * 7, pa.timestamp("ns")),
            "decimal": pa.array(
                [decimal.Decimal("12345678901234567890.12"), None, decimal.Decimal("-0.07")] * 7,
                pa.decimal128(30, 2),
            ),
            "null": pa.nulls(21),
            "required": pa.array(list(range(21)), pa.int64()),
            "uuid": pa.array(
                [uuid.UUID(int=1).bytes, None, uuid.UUID(int=255).bytes] * 7, pa.uuid()
            ),
            "category": pa.array(["x", None, "y"] * 7).dictionary_encode(),
            "seconds": pa.array([90, None, -1] * 7, pa.duration("s")),
        }
    )
    schema = types.schema
    index = schema.get_field_index("required")
    types = types.cast(schema.set(index, schema.field(index).with_nullable(False)))
    pq.write_table(
        types,
        path("pyarrow_types.parquet"),
        compression="zstd",
        data_page_version="2.0",
        version="2.6",
        row_group_size=8,
        use_dictionary=["int32", "decimal", "category"],
    )
    pq.write_table(
        pa.table({"id": [1, 2], "items": [[1], [2, 3]], "name": ["a", "b"]}),
        path("pyarrow_nested.parquet"),
    )
    small = pa.table({"id": [1, 2, 3]})
    pq.write_table(
        small,
        path("pyarrow_delta.parquet"),
        use_dictionary=False,
        column_encoding={"id": "DELTA_BINARY_PACKED"},
    )
    pq.write_table(small, path("pyarrow_brotli.parquet"), compression="brotli")


def write_duckdb():
    source = reference()
    con = duckdb.connect()
    con.register("source", source)
    con.execute(
        "COPY (SELECT id, score, name, date, elapsed FROM source) TO "
        f"'{path('duckdb_reference.parquet')}' (FORMAT PARQUET, CODEC 'GZIP')"
    )


def write_spark():
    from pyspark.sql import SparkSession
    from pyspark.sql.types import DoubleType, LongType, StringType, StructField, StructType
    from pyspark.sql.types import TimestampType

    spark = (
        SparkSession.builder.master("local[1]")
        .config("spark.sql.session.timeZone", "UTC")
        .config("spark.sql.parquet.outputTimestampType", "INT96")
        .config("spark.ui.enabled", "false")
        .getOrCreate()
    )
    schema = StructType(
        [
            StructField("id", LongType()),
            StructField("score", DoubleType()),
            StructField("name", StringType()),
            StructField("date", TimestampType()),
        ]
    )
    utc = [d and d.replace(tzinfo=datetime.UTC) for d in DATES]
    df = spark.createDataFrame(list(zip(IDS, SCORES, NAMES, utc)), schema)
    with tempfile.TemporaryDirectory() as folder:
        output = os.path.join(folder, "out")
        df.coalesce(1).write.parquet(output)
        (part,) = glob.glob(os.path.join(output, "*.parquet"))
        shutil.copy(part, path("spark_reference.parquet"))
    spark.stop()


if __name__ == "__main__":
    write_pyarrow()
    write_duckdb()
    write_spark()
