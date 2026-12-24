Getting started
===============

Installation
++++++++++++

The package is built with CMake and `nanobind <https://github.com/wjakob/nanobind>`_.

.. code-block:: bash

    pip install data-cube

Or from the sources:

.. code-block:: bash

    git clone https://github.com/xadupre/data-cube.git
    cd data-cube
    python -m pip install nanobind numpy pandas ml_dtypes cmake
    # builds the extension inside the source tree
    python setup.py build_ext --inplace
    export PYTHONPATH=$(pwd)
    # or builds and runs the C++ unit tests as well
    python setup.py build_ext --inplace --cpp-tests

Excel export requires openpyxl and matplotlib
(``pip install data-cube[excel]``).

The C++ library alone (static library, headers, CMake package
``data_cube::lib_data_cube``) is built and installed with CMake:

.. code-block:: bash

    cmake -S . -B build/cpp -DDATA_CUBE_BUILD_PYTHON=OFF -DCMAKE_INSTALL_PREFIX=dist/data-cube-cpp
    cmake --build build/cpp --parallel
    cmake --install build/cpp

The readers of Excel, SQLite and Parquet files need miniz, SQLite and zstd. CMake
downloads their sources, checks their hashes and compiles them.
``-DDATA_CUBE_WITH_EXCEL=OFF``, ``-DDATA_CUBE_WITH_SQLITE=OFF`` and
``-DDATA_CUBE_WITH_PARQUET=OFF`` remove them. Without network access,
``-DFETCHCONTENT_SOURCE_DIR_MINIZ=<dir>``, ``-DFETCHCONTENT_SOURCE_DIR_SQLITE=<dir>`` and
``-DFETCHCONTENT_SOURCE_DIR_ZSTD=<dir>`` use sources which are already unpacked.

A first cube
++++++++++++

.. code-block:: python

    import pandas
    from data_cube import DataCube, CubeViewDef

    df = pandas.DataFrame(
        [
            dict(date="2025/01/01", model_name="phi3", model_exporter="export", time_latency=0.1),
            dict(date="2025/01/02", model_name="phi3", model_exporter="export", time_latency=0.11),
            dict(date="2025/01/01", model_name="phi4", model_exporter="export", time_latency=0.1),
            dict(date="2025/01/01", model_name="phi4", model_exporter="dynamo", time_latency=0.14),
        ]
    )

    # keys and values are regular expressions
    cube = DataCube(df, time="date", keys=["model_.*"], values=["time_.*"]).load()
    print(cube.describe())

    # one row per model, one column per (metric, exporter, date)
    view = cube.view(CubeViewDef(key_index=["model_name"], values=["time_latency"]))
    print(view)

    # aggregates over models
    view = cube.view(
        CubeViewDef(
            key_index=["model_exporter"],
            values=["time_latency"],
            key_agg=["model_name"],
            agg_args="mean",
        )
    )
    print(view)

    # Excel file with one sheet per view
    cube.to_excel("cube.xlsx", views={"latency": CubeViewDef(["model_name"], ["time_latency"])})

The same in C++:

.. code-block:: cpp

    #include "cube_core/data_cube.h"

    using namespace data_cube;

    Table table = read_csv("logs.csv");
    DataCube cube({table}, "date", {"model_.*"}, {"time_.*"});
    cube.load();
    ViewDef view_def;
    view_def.key_index = {"model_name"};
    view_def.values = {"time_latency"};
    Frame view = cube.view(view_def);
    std::cout << view.to_string() << std::endl;

.. code-block:: cmake

    find_package(data_cube CONFIG REQUIRED)
    target_link_libraries(my_target PRIVATE data_cube::lib_data_cube)

Reading files
+++++++++++++

:class:`data_cube.DataCube` accepts file names and patterns. The extension selects the
reader: ``.csv``, ``.xlsx``, ``.parquet``, ``.db`` or ``.sqlite``, and ``.zip`` for an
archive of them. All readers are implemented in C++.

.. code-block:: python

    cube = DataCube(["logs/*.parquet", "logs.zip"], keys=["model_.*"], values=["time_.*"])

Several files can be read at once, mixing formats, directories, glob patterns
(``**`` matches any number of directories) and zip archives, nested ones included.
Columns are aligned by name, a missing column is filled with missing values and types
are converted into a common one. :func:`data_cube.read_files` returns one table,
:func:`data_cube.read_tables` one table per file or per sheet,
:func:`data_cube.enumerate_files` the files which would be read.
Inside directories and archives, only known extensions are read unless ``include``
is given. Optional columns record where every row comes from.

.. code-block:: python

    from data_cube import read_files

    table = read_files(
        ["logs/**/*.csv", "runs.zip", "summary.xlsx"],
        all_sheets=True,
        exclude=["*_old.*"],
        source_column="source",
        sheet_column="sheet",
    )

A callback receives a :class:`data_cube.ReadProgress` every time a file is found
(``ReadStep.Enumerate``), read (``ReadStep.Read``, with ``index``, ``total``,
``bytes`` and ``total_bytes``) and every time a column is concatenated
(``ReadStep.Concat``). Returning ``False`` cancels the operation and raises
:class:`data_cube.ReadCancelled`. It can drive a progress bar:

.. code-block:: python

    from tqdm import tqdm
    from data_cube import DataCube, ReadStep

    with tqdm(unit="B", unit_scale=True) as bar:

        def progress(p):
            if p.step == ReadStep.Read:
                bar.total = p.total_bytes
                bar.n = p.bytes
                bar.set_postfix_str(p.entry or p.path)
                bar.refresh()

        cube = DataCube.from_files(
            ["logs/*.csv", "runs.zip"], keys=["model_.*"], values=["time_.*"], progress=progress
        ).load()

The readers are also available as functions returning a table:

.. code-block:: python

    from data_cube import read_csv, read_excel, read_parquet, read_sqlite, table_to_dataframe

    table = read_excel("logs.xlsx", sheet="results")
    table = read_sqlite("logs.db", "SELECT date, model, time FROM runs WHERE time > 0")
    table = read_parquet("logs.parquet", columns=["date", "model", "time"])
    table = read_csv("logs.csv", separator=";", encoding="latin-1", date_columns=["date"])
    df = table_to_dataframe(table)

Integers, floats, strings, timestamps, durations and missing values keep their type.
A file which cannot be read raises :class:`ValueError`:

* Excel: legacy ``.xls`` files and workbooks protected by a password are not supported,
  formulas return the value stored by the last application which saved the file,
* SQLite: the database is opened read-only and the query must be a single statement;
  without a query, the database must contain a single table,
* Parquet: only flat columns, encoded with PLAIN, dictionary or RLE, compressed with
  snappy, gzip or zstd. Nested columns, other encodings and codecs, encrypted files are
  rejected with an error naming them.

Row-filtered subcubes
+++++++++++++++++++++

Use :meth:`data_cube.DataCube.subcube` to select processed rows without copying
the column buffers. The subcube can build views after the parent is released.
Positions refer to the loaded cube, not the original input; index sequences keep
their order and any duplicates. As with the parent cube, pivoting requires
unique pivot keys unless an aggregation combines them.

.. code-block:: python

    recent_rows = cube.subcube(slice(-2, None))
    selected_rows = cube.subcube([2, 0])
    view = recent_rows.view(CubeViewDef(["model_name"], ["time_latency"]))
    independent = selected_rows.materialize()

In C++, use ``cube.subcube(start, stop)`` for a half-open range or
``cube.subcube(row_positions)`` for indexed rows. ``materialize()`` copies the
processed data without rerunning preprocessing. In Python, ``subcube.data``
also makes a copy when it exports the selected rows to pandas.

Compare construction time and peak resident memory on Linux or macOS by
running ``python examples/benchmark_subcubes.py subcube`` and
``python examples/benchmark_subcubes.py clone`` in separate processes. Add
``--selection indexed`` to measure noncontiguous rows.

Behaviour notes
+++++++++++++++

* errors raise :class:`ValueError`,
* aggregations (``agg_args``) are defined by their names (``sum``, ``mean``, ``median``,
  ``min``, ``max``, ``count``, ``first``, ``last``, ``std``, ``var``, ``nunique``, ``size``),
  a callable returning one of those names per column is still allowed,
  ``agg_kwargs`` is not supported,
* formulas are a dictionary ``{name: callable}``, every callable receives a
  :class:`pandas.DataFrame` and returns a series, formulas are evaluated in order
  and see the columns added by the previous ones,
* with ``recent=True``, the cube keeps the row with the most recent date for every
  combination of keys (the last one in case of ties),
* :attr:`DataCube.data <data_cube.DataCube.data>` is a copy of the C++ data converted into
  a dataframe, modifying it has no impact on the cube,
* the column levels of a view follow the order of the keys.
