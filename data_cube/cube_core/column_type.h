/**
 * @file column_type.h
 * @brief Standalone physical type identifiers, compatible with ONNX tensor types.
 */
#pragma once

#include <cstddef>
#include <cstdint>

namespace data_cube {

/// Values 0 through 28 match TensorProto::DataType; no ONNX headers are required.
enum class ColumnType : int32_t {
  Undefined = 0,
  Float32 = 1,
  UInt8 = 2,
  Int8 = 3,
  UInt16 = 4,
  Int16 = 5,
  Int32 = 6,
  Int64 = 7,
  String = 8,
  Bool = 9,
  Float16 = 10,
  Float64 = 11,
  UInt32 = 12,
  UInt64 = 13,
  Complex64 = 14,
  Complex128 = 15,
  BFloat16 = 16,
  Float8E4M3FN = 17,
  Float8E4M3FNUZ = 18,
  Float8E5M2 = 19,
  Float8E5M2FNUZ = 20,
  UInt4 = 21,
  Int4 = 22,
  Float4E2M1 = 23,
  Float8E8M0 = 24,
  UInt2 = 25,
  Int2 = 26,
  Float6E2M3 = 27,
  Float6E3M2 = 28,
  DateTime = 1001,
  Duration = 1002,
  Object = 1003,

  UNDEFINED = Undefined,
  FLOAT = Float32,
  UINT8 = UInt8,
  INT8 = Int8,
  UINT16 = UInt16,
  INT16 = Int16,
  INT32 = Int32,
  INT64 = Int64,
  STRING = String,
  BOOL = Bool,
  FLOAT16 = Float16,
  DOUBLE = Float64,
  UINT32 = UInt32,
  UINT64 = UInt64,
  COMPLEX64 = Complex64,
  COMPLEX128 = Complex128,
  BFLOAT16 = BFloat16,
  FLOAT8E4M3FN = Float8E4M3FN,
  FLOAT8E4M3FNUZ = Float8E4M3FNUZ,
  FLOAT8E5M2 = Float8E5M2,
  FLOAT8E5M2FNUZ = Float8E5M2FNUZ,
  UINT4 = UInt4,
  INT4 = Int4,
  FLOAT4E2M1 = Float4E2M1,
  FLOAT8E8M0 = Float8E8M0,
  UINT2 = UInt2,
  INT2 = Int2,
  FLOAT6E2M3 = Float6E2M3,
  FLOAT6E3M2 = Float6E3M2,
  TIMESTAMP = DateTime,
  DURATION = Duration,
  OBJECT = Object,
};

/// Numeric includes bool and complex, but excludes temporal and object types.
bool column_type_is_numeric(ColumnType type);
bool column_type_is_complex(ColumnType type);
/// Bool is an unsigned integer type for these predicates.
bool column_type_is_integer(ColumnType type);
bool column_type_is_unsigned(ColumnType type);

/**
 * Fixed-width bytes per cell, excluding validity masks. Subbyte types occupy
 * one byte, String uses a four-byte dictionary code, temporal types use int64.
 * Object has variable-width storage and returns zero. Undefined and unknown
 * identifiers throw std::invalid_argument.
 */
size_t column_type_size(ColumnType type);

/// Lowercase dtype name, "unknown" for unrecognized identifiers.
const char *column_type_name(ColumnType type);

} // namespace data_cube
