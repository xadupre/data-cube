/**
 * @file numeric_type.h
 * @brief Native, unaligned-safe cell codecs for every ONNX numeric type.
 */
#pragma once

#include <complex>
#include <cstdint>
#include <span>

#include "cube_core/column_type.h"

namespace data_cube {

/**
 * Encode one cell in native byte order. Complex cells contain consecutive
 * native float/double real and imaginary components. Subbyte values occupy
 * the low bits of one byte; unused high bits are zero.
 *
 * Floats round to nearest, ties to even. E8M0 has no mantissa, so midpoint
 * ties round to the upper power of two, as specified by ONNX. IEEE formats
 * overflow to infinity; finite-only formats saturate to their largest value.
 * NaN is preserved where supported; fp4/fp6 reject NaN. E8M0 maps zero to its
 * smallest positive value and rejects negative input.
 *
 * Integers (including bool) require finite, integral, in-range input.
 * Non-complex types reject a nonzero or NaN imaginary component. Temporal,
 * String, Object, Undefined and unknown types are not numeric codecs.
 *
 * Throws std::invalid_argument for unsupported types, undersized spans or
 * non-integral/incompatible values; std::out_of_range for integer overflow.
 * Only the first column_type_size(type) bytes are touched.
 */
void encode_numeric(ColumnType type, long double real, long double imag, std::span<uint8_t> target);

/**
 * Decode one native cell. Rejects undersized spans, unsupported types,
 * noncanonical bool bytes and nonzero unused bits in subbyte storage with
 * std::invalid_argument. Real cells have a zero imaginary component.
 */
std::complex<long double> decode_numeric(ColumnType type, std::span<const uint8_t> source);

} // namespace data_cube
