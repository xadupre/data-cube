/**
 * @file value.h
 * @brief Scalar values, column types and timestamp helpers.
 */
#pragma once

#include <chrono>
#include <compare>
#include <complex>
#include <cstdint>
#include <string>
#include <string_view>
#include <variant>

#include "cube_core/column_type.h"

namespace data_cube {

/// Signed 64-bit nanosecond resolution for both temporal types.
using Nanoseconds = std::chrono::duration<int64_t, std::nano>;

/**
 * A naive point in time stored as a number of nanoseconds since
 * 1970-01-01 00:00:00 (no time zone, same convention as ``numpy.datetime64[ns]``).
 */
struct Timestamp {
  std::chrono::sys_time<Nanoseconds> time{};
  Timestamp() = default;
  explicit Timestamp(int64_t ns) : time(Nanoseconds{ns}) {}
  /// Nanoseconds since the epoch.
  int64_t ns() const { return time.time_since_epoch().count(); }
  /// Usual comparison operators.
  auto operator<=>(const Timestamp &) const = default;
};

/// Elapsed time in nanoseconds, independent of any timestamp.
struct Duration {
  Nanoseconds elapsed{};
  Duration() = default;
  explicit Duration(int64_t ns) : elapsed(ns) {}
  int64_t ns() const { return elapsed.count(); }
  auto operator<=>(const Duration &) const = default;
};

/**
 * A scalar value. ``std::monostate`` stands for a missing value
 * (``None`` or ``NaN`` in Python).
 */
using Value = std::variant<std::monostate, int64_t, double, std::string, Timestamp, Duration,
                           uint64_t, std::complex<double>, bool>;

/// Returns the name of a column type (``int64``, ``float64``, ``object``, ``datetime64[ns]``).
const char *column_type_name(ColumnType type);

/// Tells if a value is missing (monostate or NaN).
bool is_null(const Value &value);

/// Tells if a value is numeric (including unsigned integers, bool and complex).
bool is_number(const Value &value);

/// Converts a real numeric value into a double, NaN for non-real values.
double value_as_double(const Value &value);

/// Numeric components without reducing integer precision.
std::complex<long double> value_as_complex(const Value &value);

/**
 * Compares two values. Missing values are greater than anything else
 * (they are sorted last), numbers are compared by value whatever their type,
 * values of different kinds are ordered by kind (numbers, strings, timestamps, durations).
 *
 * @return negative, zero or positive integer
 */
int compare_values(const Value &a, const Value &b);

/// Equality based on compare_values, two missing values are equal.
bool values_equal(const Value &a, const Value &b);

/// Converts a value into a string, missing values become an empty string.
std::string value_to_string(const Value &value);

/// Formats a double with the shortest representation which round-trips.
std::string format_double(double value);

/**
 * Parses a timestamp. Supported formats are ``YYYY-MM-DD``, ``YYYY/MM/DD``,
 * ``M/D/YYYY`` optionally followed by `` HH:MM[:SS[.fffffffff]]`` (or ``T``
 * as a separator) and an optional ``Z`` or ``+HH:MM`` offset
 * (the timestamp is then converted into UTC).
 *
 * @param text string to parse
 * @param ns receives the number of nanoseconds since the epoch
 * @return true if the string was parsed
 */
bool parse_timestamp(std::string_view text, int64_t *ns);

/// Formats a timestamp as ``YYYY-MM-DD HH:MM:SS[.fffffffff]``.
std::string format_timestamp(int64_t ns);

/**
 * Parses a duration: an integer number of nanoseconds with an optional suffix
 * ``ns``, or ``[-][D day[s] ][-+][H]H:MM[:SS[.fffffffff]]`` as written by pandas
 * (``-1 days +23:00:00`` is minus one hour).
 *
 * @param text string to parse
 * @param ns receives the number of nanoseconds
 * @return true if the string was parsed
 */
bool parse_duration(std::string_view text, int64_t *ns);

/**
 * Parses a number. Leading and trailing spaces are ignored.
 *
 * @param text string to parse
 * @param value receives the parsed value
 * @return true if the full string is a number
 */
bool parse_double(std::string_view text, double *value);

/// Parses an integer, returns true if the full string is an integer.
bool parse_int64(std::string_view text, int64_t *value);

} // namespace data_cube
