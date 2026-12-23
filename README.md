# data-cube

<p align="center">
  <a href="https://github.com/xadupre/data-cube">
    <img src="docs/_static/logo.svg" alt="data-cube logo" width="280">
  </a>
</p>

[![core](https://github.com/xadupre/data-cube/actions/workflows/ci_core.yml/badge.svg)](https://github.com/xadupre/data-cube/actions/workflows/ci_core.yml)
[![Build Release Wheels](https://github.com/xadupre/data-cube/actions/workflows/build_release_wheel.yml/badge.svg)](https://github.com/xadupre/data-cube/actions/workflows/build_release_wheel.yml)
[![Build C++ Release](https://github.com/xadupre/data-cube/actions/workflows/build_release_cpp.yml/badge.svg)](https://github.com/xadupre/data-cube/actions/workflows/build_release_cpp.yml)
[![Documentation](https://github.com/xadupre/data-cube/actions/workflows/docs.yml/badge.svg)](https://github.com/xadupre/data-cube/actions/workflows/docs.yml)
[![Style](https://github.com/xadupre/data-cube/actions/workflows/style.yml/badge.svg)](https://github.com/xadupre/data-cube/actions/workflows/style.yml)
[![clang-format](https://github.com/xadupre/data-cube/actions/workflows/clang_format.yml/badge.svg)](https://github.com/xadupre/data-cube/actions/workflows/clang_format.yml)
[![Spelling](https://github.com/xadupre/data-cube/actions/workflows/spelling.yml/badge.svg)](https://github.com/xadupre/data-cube/actions/workflows/spelling.yml)
[![fuzz](https://github.com/xadupre/data-cube/actions/workflows/cq_fuzz.yml/badge.svg)](https://github.com/xadupre/data-cube/actions/workflows/cq_fuzz.yml)
[![asan-ubsan](https://github.com/xadupre/data-cube/actions/workflows/cq_asan_ubsan.yml/badge.svg)](https://github.com/xadupre/data-cube/actions/workflows/cq_asan_ubsan.yml)
[![hardening](https://github.com/xadupre/data-cube/actions/workflows/cq_hardening.yml/badge.svg)](https://github.com/xadupre/data-cube/actions/workflows/cq_hardening.yml)
[![pixi](https://github.com/xadupre/data-cube/actions/workflows/cq_pixi.yml/badge.svg)](https://github.com/xadupre/data-cube/actions/workflows/cq_pixi.yml)
[![SBOM](https://github.com/xadupre/data-cube/actions/workflows/cq_sbom.yml/badge.svg)](https://github.com/xadupre/data-cube/actions/workflows/cq_sbom.yml)
[![OpenSSF Scorecard](https://github.com/xadupre/data-cube/actions/workflows/cq_scorecard.yml/badge.svg)](https://github.com/xadupre/data-cube/actions/workflows/cq_scorecard.yml)

`data-cube` processes logs coming from experiments and builds pivot views.
It is implemented in C++ and exposed to Python with
[nanobind](https://github.com/wjakob/nanobind).

A cube is a small database where columns play specific roles:

- **time**: the date of the experiment,
- **keys**: coordinates, `(time, *keys)` identifies a row in a unique way,
- **values**: the measures, they can be aggregated.

```python
import pandas
from data_cube import DataCube, CubeViewDef

df = pandas.read_csv("logs.csv")
cube = DataCube(df, time="date", keys=["model_.*"], values=["time_.*"], recent=True).load()
view = cube.view(CubeViewDef(key_index=["model_name"], values=["time_latency"]))
cube.to_excel("report.xlsx", views={"latency": CubeViewDef(["model_name"], ["time_latency"])})
```

`DataCube` also loads `.csv`, `.xlsx`, `.parquet`, `.db` and `.sqlite` files, or zip archives
of them, with readers written in C++: `DataCube("logs/*.parquet", ...)`.

## Build

```bash
python -m pip install nanobind numpy pandas ml_dtypes cmake
python setup.py build_ext --inplace              # extension copied into data_cube/cube_py
python setup.py build_ext --inplace --cpp-tests  # also builds and runs the C++ tests
PYTHONPATH=. python -m pytest unittests/python
```

The [coverage workflow](https://github.com/xadupre/data-cube/actions/workflows/cq_coverage.yml)
checks the default branch every Monday at 06:35 UTC and runs the C++ and Python coverage tests
only when there is a new commit since the last successful report. You can also run it manually.
See the run summary for coverage totals or download the `coverage-reports-*` artifact for HTML reports.

The C++ library alone (`data_cube::lib_data_cube`):

```bash
cmake -S . -B build/cpp -DDATA_CUBE_BUILD_PYTHON=OFF -DCMAKE_INSTALL_PREFIX=dist/data-cube-cpp
cmake --build build/cpp --parallel
cmake --install build/cpp
```

Standalone C++ examples are in `examples`, `bash examples/build.sh` installs
the library, then builds and runs all of them.

With [pixi](https://pixi.sh):

```bash
pixi run -e dev build
pixi run -e dev test
```

On macOS, Pixi uses the system Apple Clang and requires Xcode Command Line Tools.

## Reduction benchmark

After building the Python extension in place, run:

```bash
python -m pip install polars  # only needed for the benchmark
PYTHONPATH=. python examples/benchmark_reductions.py --rows 1000 100000
```

The benchmark compares 12 scalar column reductions in data-cube, pandas,
NumPy and Polars on `float16`, `float32` and `float64` inputs, with and without
missing data. Use `--dtype float16` to run just the half-precision cases.
It checks that results agree before timing, ignores missing values
except for `size`, and uses sample variance and standard deviation (`ddof=1`).
Polars receives nulls in place of NaNs. On `float16` inputs, pandas, NumPy and
Polars use pre-widened `float32` values for `sum`, `mean`, `var` and `std` to
avoid overflow in half-precision reductions; data-cube reads `float16` directly.
Polars versions without a `Float16` dtype use `float32` for the other operations
as well. Floating-point results are compared with a tolerance.

The tables report median microseconds per call. Column construction and
correctness checks are outside the timed region. Data-cube uses
`ColumnBlock.reduce()` directly on each column, without creating row indices.
Use `--repeat` and `--number` to adjust the samples and calls per sample.

## Organisation

- `data_cube/cube_core`: C++ library (columns, tables, CSV, Excel, SQLite
  and Parquet readers, frames, `DataCube`),
- `data_cube/cube_py`: nanobind extension `_cubepy`,
- `data_cube/*.py`: Python API (pandas in, pandas out), Excel export,
- `examples`: standalone C++ examples,
- `fuzz`: libFuzzer harnesses,
- `cmake`: CMake helpers, download of the libraries used by the readers (miniz, SQLite, zstd),
- `third_party`: licenses of these libraries,
- `unittests/cc`, `unittests/python`: unit tests,
- `docs`: Sphinx documentation (Python API + C++ API with Doxygen/breathe).

## License

MIT, see [LICENSE](LICENSE).
