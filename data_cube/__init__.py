"""
data-cube processes logs coming from experiments and builds pivot views,
the computation is implemented in C++.
"""

__version__ = "0.1.1"

from .cube_py._cubepy import (
    ColumnBlock,
    ColumnType,
    Duration,
    FileSource,
    Frame,
    ReadCancelled,
    ReadProgress,
    ReadStep,
    Table,
    Timestamp,
    ViewDef,
    breaking_last_point,
    concat_tables,
    enumerate_files,
    excel_sheets,
    excel_sheets_bytes,
    mann_kendall,
    read_csv,
    read_csv_string,
    read_excel,
    read_excel_bytes,
    read_files,
    read_parquet,
    read_parquet_bytes,
    read_sqlite,
    read_sqlite_bytes,
    read_table,
    read_table_bytes,
    read_tables,
)
from ._convert import (
    column_to_numpy,
    dataframe_to_table,
    frame_to_dataframe,
    table_to_dataframe,
    to_column,
)
from .data_cube import CubeViewDef, DataCube
from .cube_plot import CubePlot
from ._viewer import CubeViewer
