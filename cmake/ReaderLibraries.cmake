# Downloads the C libraries used by the file readers, at configure time and only for the
# enabled readers. Every archive is an official release checked against its hash.
#
# Without network access, unpack an archive and set FETCHCONTENT_SOURCE_DIR_MINIZ,
# FETCHCONTENT_SOURCE_DIR_SQLITE or FETCHCONTENT_SOURCE_DIR_ZSTD to its directory.
#
# After an update, change the versions in sbom.cdx.json and the licenses in third_party/.

include(FetchContent)

# SOURCE_SUBDIR names a missing directory: the sources are compiled by data_cube_add_readers,
# the build files of the libraries are not used.
set(_data_cube_libraries)

if(DATA_CUBE_WITH_EXCEL OR DATA_CUBE_WITH_PARQUET OR DATA_CUBE_WITH_ZIP)
  FetchContent_Declare(
      miniz
      URL https://github.com/richgel999/miniz/releases/download/3.1.2/miniz-3.1.2.zip
      URL_HASH SHA256=f0446d863f9c19926ad9483c523fdc42e42b8d4a6a431d27e09d49c79a140d9a
      SOURCE_SUBDIR data_cube_unused)
  list(APPEND _data_cube_libraries miniz)
endif()

if(DATA_CUBE_WITH_SQLITE)
  FetchContent_Declare(
      sqlite
      URL https://www.sqlite.org/2026/sqlite-amalgamation-3550000.zip
      URL_HASH SHA3_256=d1ae05ff834bde94ce8d795034d3727ea12fae09711b96703539ba580b824214
      SOURCE_SUBDIR data_cube_unused)
  list(APPEND _data_cube_libraries sqlite)
endif()

if(DATA_CUBE_WITH_PARQUET)
  FetchContent_Declare(
      zstd
      URL https://github.com/facebook/zstd/releases/download/v1.6.0/zstd-1.6.0.tar.gz
      URL_HASH SHA256=2ba599ae2a257976278e7e71e998433a387bfd18aa7b78678229fd5d84f5e9b8
      SOURCE_SUBDIR data_cube_unused)
  list(APPEND _data_cube_libraries zstd)
endif()

if(_data_cube_libraries)
  FetchContent_MakeAvailable(${_data_cube_libraries})
endif()

if(DATA_CUBE_WITH_PARQUET)
  # Only the decoder.
  file(GLOB DATA_CUBE_ZSTD_SOURCES
      "${zstd_SOURCE_DIR}/lib/common/*.c" "${zstd_SOURCE_DIR}/lib/decompress/*.c")
endif()
