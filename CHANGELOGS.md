# Changelog

All notable changes to this project are documented in this file.
The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.0.0/).

## [0.1.1] – Unreleased

### New Features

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

### Bug Fixes

- Timestamps outside the range of int64 nanoseconds (years 1677-2262) are rejected
  instead of overflowing, a float time outside that range raises `ValueError`
  (both found by the fuzzers).
- `DATA_CUBE_HARDENING=ON` applies `-z nodlopen` to executables only,
  the Python extension can be imported again.
