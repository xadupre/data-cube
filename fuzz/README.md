# Fuzz harnesses

[libFuzzer](https://llvm.org/docs/LibFuzzer.html) harnesses for the C++ library.

| File                  | Entry point fuzzed                                                  |
|-----------------------|---------------------------------------------------------------------|
| `fuzz_read_csv.cc`    | `read_csv_string` with separators `,`, `;` and tab                  |
| `fuzz_timestamp.cc`   | `parse_timestamp` (round trip with `format_timestamp`), `parse_double`, `parse_int64` |
| `fuzz_data_cube.cc`   | CSV → `DataCube::load`, `describe`, `view`, aggregated `view`, `cube_time` |
| `make_seed_corpus.cc` | *(seed generator, not a fuzzer)*                                    |

`std::invalid_argument` is the documented way to reject invalid inputs,
every other exception, crash or sanitizer report is a finding.

## Build and run

The harnesses require Clang:

```bash
CC=clang CXX=clang++ cmake -S . -B build/fuzz -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DDATA_CUBE_BUILD_FUZZERS=ON -DDATA_CUBE_FUZZER_SANITIZERS=address,undefined \
    -DDATA_CUBE_BUILD_PYTHON=OFF -DDATA_CUBE_INSTALL=OFF
cmake --build build/fuzz
./build/fuzz/make_seed_corpus seeds/read_csv seeds/timestamp seeds/data_cube
./build/fuzz/fuzz_data_cube seeds/data_cube -max_total_time=60
```
