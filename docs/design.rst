Design
======

The repository follows the same organisation as
`onnx-light <https://github.com/xadupre/onnx-light>`_.

.. code-block:: text

    data_cube/
        cube_core/      C++ library lib_data_cube (no Python dependency)
            value.h        scalars (Value), column types, timestamps
            column_block.h typed column-major blocks with missing values
            table.h        named columns, CSV reader, group by
            frame.h        result of a view, multi-level indices on both axes
            data_cube.h    DataCube, ViewDef
            stats.h        breaking_last_point, mann_kendall
        cube_py/        nanobind extension _cubepy
        data_cube.py    Python API (pandas in, pandas out)
        cube_plot.py    plots added to the Excel export
    unittests/
        cc/             C++ unit tests (googletest)
        python/         Python unit tests
    examples/           standalone C++ examples
    fuzz/               libFuzzer harnesses

Data model
++++++++++

A :cpp:class:`data_cube::ColumnBlock` stores multiple columns of the same type.
``ColumnType`` uses the signed 32-bit identifiers of ONNX ``TensorProto::DataType``
(0 through 28), including all integer, floating-point, boolean and complex formats.
Like onnx-light, it adds ``TIMESTAMP`` / ``DateTime`` (1001) and ``DURATION`` /
``Duration`` (1002). ``UNDEFINED`` is not a storage type.
The existing ``Int64``, ``Float64`` and ``String`` names remain available as
aliases of ``INT64``, ``DOUBLE`` and ``STRING``. Timestamps and durations expose
C++ chrono time points and elapsed times respectively, backed by
signed 64-bit nanosecond counts. Python conversions preserve them as
``datetime64[ns]`` and ``timedelta64[ns]`` rather than converting to numbers.
Numeric Python conversions retain the NumPy dtype; ``ml_dtypes`` provides the
bfloat16, float8/6/4 and int4/2 variants. Sub-byte formats use one byte per cell
internally (not ONNX's packed tensor representation). ``from_numeric()`` and
``numeric_bytes()`` exchange native-endian bytes. Explicit casts validate integer
ranges and round floating-point values to nearest, ties to even (E8M0 midpoint
ties round upward). IEEE formats overflow to infinity; finite-only formats saturate.
Values are contiguous in column-major order, at offset
``column * num_rows + row``. Floats use NaN as missing values; integers,
timestamps and durations have a contiguous validity mask with the same layout. String
columns store ``int32_t`` codes into a dictionary of unique strings shared by
all columns in the block. Code ``-1`` marks a missing value, distinct from a
valid empty string. Codes are local to their backing block and are remapped
when copying values between dictionaries. In C++, ``string_codes()`` replaces
the old raw ``strings()`` accessor; use ``get()`` or ``string_at()`` for decoded
values and ``is_null()`` instead of ``valid()`` for string missingness.

A value that does not fit promotes the entire block (``int64`` + ``float64``
gives ``float64``, anything with a string gives a string). Explicitly typed narrow
numeric blocks retain their dtype on numeric assignment, rejecting nonintegral or
out-of-range integer values rather than wrapping. Incompatible numeric and temporal
types merge into ``Object`` (1003), preserving each scalar's type and precision.
This keeps stacked mixed-metric side-by-side results usable for arithmetic.
``Object`` stores C++ scalar variants, not Python objects.
Masked integer formats other than legacy int64, and masked float4/6 arrays
without NaN, export as object arrays. Int64 retains its existing float64 export
when missing values are present. Valid temporal values using NumPy's
reserved NaT count are rejected, including inside heterogeneous blocks.

A :cpp:class:`data_cube::Table` holds one or more blocks per type. Adding a block
shares its storage instead of copying its values. A separate index preserves
logical column order for positional access, selection, concatenation and display.
Replacing a column keeps its logical position even if its type changes.
``Table::blocks(type)`` exposes the physical blocks; their order is independent
of the logical order. ``Table::consolidate()`` explicitly merges blocks of each
type into a single contiguous block; an overload merges only one type.
``Table::column`` returns a single-column snapshot sharing storage until modified.
Modifying the snapshot does not change the table; replace it with
``Table::add_column`` or ``Table::add_block``.
A :cpp:class:`data_cube::Frame` is the equivalent of a :class:`pandas.DataFrame`
with a :class:`pandas.MultiIndex` on both axes, every level is stored as a column.
The cube uses the timestamp type for its time level. Temporal ``min``, ``max``,
``first``, ``last``, ``mean`` and ``median`` retain the input type; ``std``
returns a duration. Fractional nanoseconds are truncated toward zero.
``sum`` is defined for durations (zero for an empty group), not timestamps.
``count``, ``size`` and ``nunique`` return integer counts as with other types.
Numeric selections (``min``, ``max``, ``first``, ``last``) preserve the input type,
including empty groups. Other numeric reductions accumulate in widened types:
integer sums return int64 or uint64 with overflow checks; real and complex
reductions return float64 and complex128 respectively. Complex ordering is
lexicographic (real component, then imaginary component), and complex variance
and standard deviation return real values using squared magnitudes.
Change detection requires real-valued metrics and rejects complex inputs.

Loading
+++++++

:cpp:func:`data_cube::DataCube::load`:

1. adds the missing columns defined by ``fill_missing`` to every piece and concatenates them,
2. selects time, keys, values, ignored columns with the filters
   (a filter is a regular expression if it contains one of ``"^.*+{}``),
3. converts the time column into timestamps,
4. removes duplicated rows (``recent=true``) or raises an exception,
5. applies the formulas,
6. counts the distinct values of every key (used to remove keys with a unique value
   from a view),
7. replaces all dates by the last one if ``keep_last_date`` is true.

Views
+++++

:cpp:func:`data_cube::DataCube::view` follows these steps:
optional fix of keys changing over time, optional aggregation over ``key_agg``,
removal of keys with a unique value, ordering of column levels, removal of rows
with only missing values, pivot (``key_index`` gives the rows, the other keys give
the columns, the first column level is ``METRICS``), and finally the sort of both axes.

Quality checks
++++++++++++++

Besides the unit tests (``ci_core.yml``), the following workflows run daily
when a commit landed on ``main`` during the last 24 hours, or on demand:

* ``cq_fuzz.yml``: builds the libFuzzer harnesses of folder ``fuzz`` with Clang,
  AddressSanitizer and UndefinedBehaviorSanitizer, and runs every one of them
  (also on every pull request modifying the C++ library),
* ``cq_asan_ubsan.yml``: C++ and Python unit tests on a build instrumented with
  AddressSanitizer and UndefinedBehaviorSanitizer,
* ``cq_hardening.yml``: unit tests with the OpenSSF compiler hardening flags
  (``-DDATA_CUBE_HARDENING=ON``) on Linux (gcc, clang), macOS and Windows,
* ``cq_pixi.yml``: builds and tests in the `pixi <https://pixi.sh>`_ environment
  defined by ``pixi.toml``,
* ``cq_sbom.yml``: validates the CycloneDX software bill of materials ``sbom.cdx.json``,
* ``cq_scorecard.yml``: `OpenSSF Scorecard <https://scorecard.dev>`_ analysis (weekly).

Dependabot updates the GitHub actions and the Python dependencies every month.
