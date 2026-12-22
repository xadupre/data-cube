# Third-party libraries

CMake downloads these C libraries and compiles them into `lib_data_cube`, see
`cmake/ReaderLibraries.cmake` for the versions, the archives and their hashes. This folder only
keeps their licenses, which are distributed with the wheels and the installed library.

| Library | Used for | CMake options | License |
|---------|----------|---------------|---------|
| [miniz](https://github.com/richgel999/miniz) | zip container of `.xlsx`, gzip pages of Parquet | `DATA_CUBE_WITH_EXCEL`, `DATA_CUBE_WITH_PARQUET` | MIT |
| [SQLite](https://www.sqlite.org) | `.db`, `.sqlite` | `DATA_CUBE_WITH_SQLITE` | public domain (`blessing`) |
| [zstd](https://github.com/facebook/zstd) | zstd pages of Parquet (decoder only) | `DATA_CUBE_WITH_PARQUET` | BSD-3-Clause |
