# Vendored libraries

These C sources are compiled into `lib_data_cube` by the file readers. They are
unmodified copies of official releases, nothing has to be installed on the system.

| Library | Version | Used for | CMake options | License |
|---------|---------|----------|---------------|---------|
| [miniz](https://github.com/richgel999/miniz) | 3.1.2 | zip container of `.xlsx`, gzip pages of Parquet | `DATA_CUBE_WITH_EXCEL`, `DATA_CUBE_WITH_PARQUET` | MIT |
| [SQLite](https://www.sqlite.org) | 3.55.0 | `.db`, `.sqlite` | `DATA_CUBE_WITH_SQLITE` | public domain (`blessing`) |
| [zstd](https://github.com/facebook/zstd) | 1.6.0 | zstd pages of Parquet (decoder only) | `DATA_CUBE_WITH_PARQUET` | BSD-3-Clause |

## Origin

| Archive | Hash |
|---------|------|
| `https://github.com/richgel999/miniz/releases/download/3.1.2/miniz-3.1.2.zip` | sha256 `f0446d863f9c19926ad9483c523fdc42e42b8d4a6a431d27e09d49c79a140d9a` |
| `https://www.sqlite.org/2026/sqlite-amalgamation-3550000.zip` | sha3-256 `d1ae05ff834bde94ce8d795034d3727ea12fae09711b96703539ba580b824214` |
| `https://github.com/facebook/zstd/releases/download/v1.6.0/zstd-1.6.0.tar.gz` | sha256 `2ba599ae2a257976278e7e71e998433a387bfd18aa7b78678229fd5d84f5e9b8` |

## Update

1. Download the new archive and check its hash.
2. Copy `miniz.c`, `miniz.h` and `LICENSE`; `sqlite3.c` and `sqlite3.h`; or, for
   zstd, `lib/zstd.h`, `lib/zstd_errors.h`, `LICENSE` and `zstddeclib.c`, which
   `build/single_file_libs/create_single_file_decoder.sh` generates.
3. Update the versions and hashes above, and the versions in `sbom.cdx.json`.
