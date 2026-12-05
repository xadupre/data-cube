/**
 * @file value.h
 * @brief Scalar values, column types and timestamp helpers.
 */
#pragma once

#include <chrono>
#include <compare>
#include <cstdint>
#include <string>
#include <string_view>
#include <variant>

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

/// Physical type of a column.
enum class ColumnType : uint8_t {
  Int64 = 0,    ///< signed 64-bit integers with a validity mask
  Float64 = 1,  ///< doubles, missing values are NaN
  String = 2,   ///< Dictionary-encoded UTF-8 strings (-1 means missing)
  DateTime = 3, ///< timestamps (nanoseconds) with a validity mask
  Duration = 4, ///< elapsed time (nanoseconds) with a validity mask
};

/**
 * A scalar value. ``std::monostate`` stands for a missing value
 * (``None`` or ``NaN`` in Python).
 */
using Value = std::variant<std::monostate, int64_t, double, std::string, Timestamp, Duration>;

/// Returns the name of a column type (``int64``, ``float64``, ``object``, ``datetime64[ns]``).
const char *column_type_name(ColumnType type);

/// Tells if a value is missing (monostate or NaN).
bool is_null(const Value &value);

/// Tells if a value is a number (int64 or double, NaN included).
bool is_number(const Value &value);

/// Converts a numerical value into a double, NaN if the value is not a number.
double value_as_double(const Value &value);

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
