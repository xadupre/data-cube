# Changelog

All notable changes to this project are documented in this file.
The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.0.0/).

## [0.1.0] – Unreleased

### New Features

- `DataCube`, a C++ port of `CubeLogs` (`yobx/helpers/cube_helper.py` in
  [yet-another-onnx-builder](https://github.com/xadupre/yet-another-onnx-builder)):
  loading from dataframes, list of dictionaries, CSV and zip files, formulas,
  deduplication of recent rows, pivot views with aggregation, side-by-side
  comparison of configurations, detection of changes on the last date and Excel export.
- C++ library `data_cube::lib_data_cube` (typed columns, tables, CSV reader, frames)
  usable without Python, Python bindings built with nanobind.
