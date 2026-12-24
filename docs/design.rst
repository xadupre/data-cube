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
            readers.h      Excel, SQLite, Parquet readers, multi-file reader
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
    cmake/              download of the libraries used by the readers (miniz, SQLite, zstd)
    third_party/        licenses of these libraries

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

CPU reductions
+++++++++++++++

The standalone CMake target ``data_compute_cpu::data_compute_cpu`` has no
dependency on the cube, Python or pandas. Its public header,
``data_compute_cpu/moments.h``, takes a borrowed native-endian ``ColumnView``
or ``Float16View``, optional validity information and a ``Rows`` selection.
The caller owns the buffers and must keep them alive and supply in-bounds rows. ``cube_core`` owns
group membership, detects contiguous row ranges and maps the numeric result to
the existing float64 output of ``mean``, ``var`` and ``std``. It borrows the
buffer and packed missing bitmap from the selected ``ColumnBlock`` without
materializing a list of ``Value`` objects. It uses cached counts for whole-column
``count`` and certifies complete columns so kernels can omit NaN checks. Mixed
columns use scalar moments that consult the bitmap before loading values.
Complete float32 columns also use scalar moments when ``long double`` is wider
than double, avoiding the cost of widening SIMD lanes before the ordered sum.
Standalone callers can still use a byte mask and input NaN detection. Indexed
groups keep their original row order and only
pack four values at a time on the AVX path. Float16 uses the scalar backend and
widens each binary16 value exactly as it is read, without converting the whole
column. Other dtypes keep their original reduction paths.

Both backends ignore NaNs and masked cells (not infinities). The mean uses the
original ordered ``long double`` accumulation. Unlike the population moments
used by normalization kernels, this reduction computes variance in a second,
centered pass and divides by ``n - 1``. Empty groups have a missing mean, and
groups with fewer than two valid values have missing variance and standard
deviation. The AVX implementation widens float32 lanes to double. On targets
with wider ``long double``, it vectorizes exact leading subtractions, applies
the residual center in ``long double``, and keeps squares and their ordered
sum wide. Lanes whose subtraction would lose precision use the scalar path.
On targets where ``long double`` is already double, AVX also squares the
deviations. Tests require exact agreement with the scalar reference for both
moments, including on an input sensitive to repeated rounding ties.

AVX code lives in its own translation unit. Dispatch checks CPU AVX/OSXSAVE
and XMM/YMM OS state before calling it; unsupported platforms and groups with
fewer than four selected rows use the scalar reference.

To build and test the kernels independently:

.. code-block:: bash

    cmake -S data_compute_cpu -B build/cpu -DCMAKE_BUILD_TYPE=Release
    cmake --build build/cpu --parallel
    ctest --test-dir build/cpu -V
    ./build/cpu/test_data_compute_cpu --require-avx  # On a compatible x86 machine

Use a separate build directory with ``-DDATA_COMPUTE_CPU_ENABLE_AVX=OFF`` to
test an automatic scalar-only build.

For a Python comparison with pandas, NumPy and Polars, see
:ref:`l-plot-benchmark-reductions`.

Grouped benchmark
~~~~~~~~~~~~~~~~~

``examples/benchmark_moments`` benchmarks ``Frame::group_by_index_level``
from grouping and sorting an existing frame through construction of the
result frame. Timings include row selection and indexed loads; fixture
construction is outside the timed region. The program prints the median of
seven runs, the selected backend and a checksum for each case. It can build
against both the old and new installed packages. Build and install each
revision with ``-DDATA_CUBE_BUILD_PYTHON=OFF -DCMAKE_BUILD_TYPE=Release``,
then configure the *same* example sources separately against each prefix:

.. code-block:: bash

    cmake -S examples/benchmark_moments -B build/bench-old \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=/path/to/old/install
    cmake -S examples/benchmark_moments -B build/bench-new \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=/path/to/new/install
    cmake --build build/bench-old --parallel
    cmake --build build/bench-new --parallel
    ./build/bench-old/benchmark_moments
    ./build/bench-new/benchmark_moments

Example results (AMD EPYC 7763, GCC 13.3, Release; baseline ``8f89405``).
The scalar column uses the new library built with AVX disabled.

.. list-table::
   :header-rows: 1

   * - Input
     - Groups × rows
     - Legacy (ms)
     - AVX (ms)
     - Scalar (ms)
   * - float32 contiguous
     - 256 × 8
     - 1.022
     - 0.538
     - 0.522
   * - float32 contiguous
     - 32 × 8192
     - 136.687
     - 81.130
     - 81.138
   * - float64 contiguous
     - 256 × 8
     - 0.765
     - 0.536
     - 0.523
   * - float64 contiguous
     - 32 × 8192
     - 106.404
     - 81.207
     - 81.117
   * - float32 indexed
     - 256 × 8
     - 1.123
     - 0.634
     - 0.622
   * - float32 indexed
     - 32 × 8192
     - 181.751
     - 127.017
     - 127.849
   * - float64 indexed
     - 256 × 8
     - 0.871
     - 0.632
     - 0.618
   * - float64 indexed
     - 32 × 8192
     - 151.598
     - 126.519
     - 126.112

The printed checksums matched in all cases. Both new paths improved on the
legacy pipeline in this run, but the timings do not show a consistent gain
from AVX over the new scalar path.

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
