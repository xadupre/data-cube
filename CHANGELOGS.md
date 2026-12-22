# Changelog

All notable changes to this project are documented in this file.
The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.0.0/).

## [0.1.1] – Unreleased

### New Features

- Readers for Excel (`read_excel`), SQLite (`read_sqlite`) and Parquet (`read_parquet`)
  files, written in C++ on top of vendored miniz, SQLite and zstd, and exposed to
  Python. `DataCube` loads `.xlsx`, `.parquet`, `.db` and `.sqlite` files, including
  inside zip archives. CMake options `DATA_CUBE_WITH_EXCEL`, `DATA_CUBE_WITH_SQLITE`
  and `DATA_CUBE_WITH_PARQUET` disable them.
- `read_csv` supports several encodings, another quote character, explicit column
  types and date columns.
- The cube viewer exposes `DataCubeViewer.mount(element, snapshot, {host})` so
  that other applications can embed several viewers in a page and compute the
  reductions with the C++ addon. GitHub releases ship it prebuilt in
  `data-cube-viewer-<platform>` archives; see `examples/embed_viewer`.
- `ColumnType` now uses ONNX `TensorProto::DataType` identifiers for all
  standard numeric types, with onnx-light-compatible `TIMESTAMP` and `DURATION`
  extensions. Numeric columns support integer, floating-point, boolean and
  complex formats, including low-precision float and sub-byte types; Python
  conversions preserve NumPy dtypes and use `ml_dtypes` for extended formats.
- `DataCube`, implemented in C++ and exposed to Python:
  loading from dataframes, list of dictionaries, CSV and zip files, formulas,
  deduplication of recent rows, pivot views with aggregation, side-by-side
  comparison of configurations, detection of changes on the last date and Excel export.
- C++ library `data_cube::lib_data_cube` (typed columns, tables, CSV reader, frames)
  usable without Python, Python bindings built with nanobind.
- libFuzzer harnesses (`fuzz/`), quality workflows (fuzz, ASan/UBSan, hardening,
  pixi, SBOM, OpenSSF Scorecard), `pixi.toml` and `sbom.cdx.json`.

### Changes

- Replace `Column` with `ColumnBlock` in the C++ and Python APIs. A block stores
  homogeneous columns contiguously in column-major order; `Table` keeps their
  logical order separately and can consolidate multiple blocks of the same type.
- Mixed numeric and temporal metrics in side-by-side results retain their scalar
  types instead of being converted to strings. `ColumnType` keeps its existing
  `Int64`, `Float64`, `String`, `DateTime` and `Duration` names as aliases.

### Bug Fixes

- Preserve exact `uint64` side-by-side comparisons, infer complex types from
  Python numeric sequences, and avoid order-dependent signed integer sum
  overflow when intermediate values cancel.
- Timestamps outside the range of int64 nanoseconds (years 1677-2262) are rejected
  instead of overflowing, a float time outside that range raises `ValueError`
  (both found by the fuzzers).
- `DATA_CUBE_HARDENING=ON` applies `-z nodlopen` to executables only,
  the Python extension can be imported again.
