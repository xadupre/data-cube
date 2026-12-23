/**
 * @file read_parquet.cc
 * @brief Reader for the flat columns of Parquet files.
 *
 * Every size read from the file is checked before being used, see
 * https://parquet.apache.org/docs/file-format/.
 */
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "cube_core/detail/reader_helpers.h"
#include "cube_core/readers.h"

#ifdef DATA_CUBE_WITH_PARQUET

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <string_view>
#include <unordered_set>
#include <utility>

#include "miniz.h"
#include "zstd.h"

namespace data_cube {

namespace {

[[noreturn]] void fail(const std::string &message) {
  throw std::invalid_argument("Unable to read the Parquet file: " + message);
}

using Bytes = std::vector<uint8_t>;

/// Reads a little-endian integer.
template <typename T> T load(const uint8_t *p) {
  T res = 0;
  for (size_t i = 0; i < sizeof(T); ++i)
    res = static_cast<T>(res | static_cast<T>(static_cast<T>(p[i]) << (8 * i)));
  return res;
}

/// A bounded view on bytes consumed from the front.
class Cursor {
public:
  Cursor() = default;
  Cursor(const uint8_t *data, size_t size) : data_(data), size_(size) {}

  size_t size() const { return size_; }
  const uint8_t *take(size_t n) {
    if (n > size_)
      fail("unexpected end of data.");
    const uint8_t *res = data_;
    data_ += n;
    size_ -= n;
    return res;
  }
  Cursor split(size_t n) { return Cursor(take(n), n); }
  uint8_t byte() { return *take(1); }
  uint64_t varint() {
    uint64_t res = 0;
    for (int shift = 0; shift < 64; shift += 7) {
      const uint8_t b = byte();
      res |= static_cast<uint64_t>(b & 0x7F) << shift;
      if (b < 0x80)
        return res;
    }
    fail("invalid variable-length integer.");
  }

private:
  const uint8_t *data_ = nullptr;
  size_t size_ = 0;
};

// ------------------------------------------------- metadata, Thrift compact protocol

class Thrift {
public:
  enum Type {
    Stop = 0,
    True = 1,
    False = 2,
    Byte = 3,
    I16,
    I32,
    I64,
    Double,
    Binary,
    List,
    Set,
    Map,
    Struct,
    Uuid
  };

  explicit Thrift(Cursor cursor) : cursor_(cursor) {}

  size_t remaining() const { return cursor_.size(); }

  /// Calls ``on_field(id, type)`` for every field, it returns false to skip the value.
  template <typename F> void read_struct(F on_field) {
    enter();
    int64_t id = 0;
    while (true) {
      const uint8_t head = cursor_.byte();
      const int type = head & 0x0F;
      if (type == Stop)
        break;
      id = (head >> 4) != 0 ? id + (head >> 4) : zigzag();
      if (id < INT16_MIN || id > INT16_MAX)
        fail("the metadata is invalid (field id).");
      if (!on_field(id, type))
        skip(type);
    }
    --depth_;
  }

  /// Calls ``on_item(type)`` for every item of a list.
  template <typename F> void read_list(int type, F on_item) {
    expect(type, List);
    const auto [count, item] = list_header();
    for (uint64_t i = 0; i < count; ++i)
      on_item(item);
  }

  int64_t integer(int type) {
    if (type == Byte)
      return static_cast<int8_t>(cursor_.byte());
    if (type != I16 && type != I32 && type != I64)
      fail("the metadata is invalid (integer expected).");
    return zigzag();
  }
  std::string binary(int type) {
    expect(type, Binary);
    const uint64_t n = cursor_.varint();
    const uint8_t *p = cursor_.take(static_cast<size_t>(std::min<uint64_t>(n, SIZE_MAX)));
    return std::string(reinterpret_cast<const char *>(p), static_cast<size_t>(n));
  }
  static bool boolean(int type) {
    if (type != True && type != False)
      fail("the metadata is invalid (boolean expected).");
    return type == True;
  }
  static void expect(int type, int expected) {
    if (type != expected)
      fail("the metadata is invalid.");
  }

private:
  void enter() {
    if (++depth_ > 32)
      fail("the metadata is nested too deeply.");
  }
  int64_t zigzag() {
    const uint64_t v = cursor_.varint();
    return static_cast<int64_t>((v >> 1) ^ (~(v & 1) + 1));
  }
  std::pair<uint64_t, int> list_header() {
    const uint8_t head = cursor_.byte();
    const uint64_t count = (head >> 4) == 15 ? cursor_.varint() : head >> 4;
    // Every item takes at least one byte.
    if (count > cursor_.size())
      fail("the metadata is truncated.");
    return {count, head & 0x0F};
  }
  void skip(int type, bool in_container = false) {
    switch (type) {
    case True:
    case False:
      if (in_container)
        cursor_.byte();
      return;
    case Byte:
      cursor_.byte();
      return;
    case I16:
    case I32:
    case I64:
      cursor_.varint();
      return;
    case Double:
      cursor_.take(8);
      return;
    case Uuid:
      cursor_.take(16);
      return;
    case Binary:
      binary(type);
      return;
    case List:
    case Set: {
      enter();
      const auto [count, item] = list_header();
      for (uint64_t i = 0; i < count; ++i)
        skip(item, true);
      --depth_;
      return;
    }
    case Map: {
      enter();
      const uint64_t count = cursor_.varint();
      if (count > cursor_.size())
        fail("the metadata is truncated.");
      if (count > 0) {
        const uint8_t types = cursor_.byte();
        for (uint64_t i = 0; i < count; ++i) {
          skip(types >> 4, true);
          skip(types & 0x0F, true);
        }
      }
      --depth_;
      return;
    }
    case Struct:
      read_struct([](int64_t, int) { return false; });
      return;
    default:
      fail("the metadata is invalid (unknown type).");
    }
  }

  Cursor cursor_;
  int depth_ = 0;
};

enum Physical { BOOLEAN, INT32, INT64, INT96, FLOAT, DOUBLE, BYTE_ARRAY, FIXED };

/// Meaning of a column, whatever annotation it comes from.
enum class Logical {
  None,
  String,
  Decimal,
  Date,
  Time,
  Timestamp,
  Integer,
  Null,
  Uuid,
  Float16,
  Interval,
  Duration,
  Nested
};

struct SchemaElement {
  std::string name;
  int64_t physical = -1;
  int64_t type_length = 0;
  int64_t repetition = 0;
  int64_t children = 0;
  int64_t converted = -1;
  int64_t scale = 0;
  Logical logical = Logical::None;
  int64_t ns_per_tick = 1;
  int64_t bits = 0;
  bool is_signed = true;
};

/// A leaf of the schema.
struct Leaf {
  SchemaElement element;
  bool nested = false;
  size_t top_level = 0; ///< position among the children of the root
};

struct ColumnChunk {
  bool has_metadata = false;
  bool encrypted = false;
  bool external = false;
  int64_t physical = -1;
  int64_t codec = 0;
  int64_t num_values = 0;
  int64_t compressed_size = 0;
  int64_t data_offset = 0;
  int64_t dictionary_offset = 0;
};

struct RowGroup {
  std::vector<ColumnChunk> columns;
  int64_t num_rows = 0;
};

struct FileMetadata {
  std::vector<SchemaElement> schema;
  std::vector<RowGroup> row_groups;
  std::string arrow_schema;
};

int64_t read_time_unit(Thrift &thrift) {
  int64_t ns_per_tick = 0;
  thrift.read_struct([&](int64_t id, int) {
    ns_per_tick = id == 1 ? 1000000 : (id == 2 ? 1000 : (id == 3 ? 1 : 0));
    return false;
  });
  if (ns_per_tick == 0)
    fail("unknown time unit.");
  return ns_per_tick;
}

void read_logical_type(Thrift &thrift, SchemaElement *element) {
  thrift.read_struct([&](int64_t id, int type) {
    static constexpr std::pair<int, Logical> types[] = {
        {1, Logical::String},  {2, Logical::Nested},    {3, Logical::Nested},
        {4, Logical::String},  {5, Logical::Decimal},   {6, Logical::Date},
        {7, Logical::Time},    {8, Logical::Timestamp}, {10, Logical::Integer},
        {11, Logical::Null},   {12, Logical::String},   {14, Logical::Uuid},
        {15, Logical::Float16}};
    for (const auto &[key, logical] : types) {
      if (key == id)
        element->logical = logical;
    }
    if (type != Thrift::Struct)
      return false;
    thrift.read_struct([&](int64_t field, int field_type) {
      if (id == 5 && field == 1) {
        element->scale = thrift.integer(field_type);
      } else if ((id == 7 || id == 8) && field == 2) {
        Thrift::expect(field_type, Thrift::Struct);
        element->ns_per_tick = read_time_unit(thrift);
      } else if (id == 10 && field == 1) {
        element->bits = thrift.integer(field_type);
      } else if (id == 10 && field == 2) {
        element->is_signed = Thrift::boolean(field_type);
      } else {
        return false;
      }
      return true;
    });
    return true;
  });
}

/// Older files only have the converted type.
void apply_converted_type(SchemaElement *element) {
  if (element->logical != Logical::None)
    return;
  const int64_t type = element->converted;
  if (type == 0 || type == 4 || type == 19) {
    element->logical = Logical::String;
  } else if (type >= 1 && type <= 3) {
    element->logical = Logical::Nested;
  } else if (type == 5) {
    element->logical = Logical::Decimal;
  } else if (type == 6) {
    element->logical = Logical::Date;
  } else if (type >= 7 && type <= 10) {
    element->logical = type <= 8 ? Logical::Time : Logical::Timestamp;
    element->ns_per_tick = type % 2 != 0 ? 1000000 : 1000;
  } else if (type >= 11 && type <= 18) {
    element->logical = Logical::Integer;
    element->bits = int64_t{8} << ((type - 11) % 4);
    element->is_signed = type >= 15;
  } else if (type == 21) {
    element->logical = Logical::Interval;
  }
}

SchemaElement read_schema_element(Thrift &thrift) {
  SchemaElement res;
  thrift.read_struct([&](int64_t id, int type) {
    switch (id) {
    case 1:
      res.physical = thrift.integer(type);
      return true;
    case 2:
      res.type_length = thrift.integer(type);
      return true;
    case 3:
      res.repetition = thrift.integer(type);
      return true;
    case 4:
      res.name = thrift.binary(type);
      return true;
    case 5:
      res.children = thrift.integer(type);
      return true;
    case 6:
      res.converted = thrift.integer(type);
      return true;
    case 7:
      res.scale = thrift.integer(type);
      return true;
    case 10:
      Thrift::expect(type, Thrift::Struct);
      read_logical_type(thrift, &res);
      return true;
    default:
      return false;
    }
  });
  if (!detail::is_utf8(res.name))
    fail("a column name is not valid UTF-8.");
  apply_converted_type(&res);
  return res;
}

ColumnChunk read_column_chunk(Thrift &thrift) {
  ColumnChunk res;
  thrift.read_struct([&](int64_t id, int type) {
    res.external = res.external || id == 1;
    res.encrypted = res.encrypted || id == 8 || id == 9;
    if (id != 3)
      return false;
    Thrift::expect(type, Thrift::Struct);
    res.has_metadata = true;
    thrift.read_struct([&](int64_t field, int field_type) {
      int64_t *value = field == 1    ? &res.physical
                       : field == 4  ? &res.codec
                       : field == 5  ? &res.num_values
                       : field == 7  ? &res.compressed_size
                       : field == 9  ? &res.data_offset
                       : field == 11 ? &res.dictionary_offset
                                     : nullptr;
      if (value == nullptr)
        return false;
      *value = thrift.integer(field_type);
      return true;
    });
    return true;
  });
  return res;
}

FileMetadata read_file_metadata(Cursor footer) {
  FileMetadata res;
  Thrift thrift(footer);
  thrift.read_struct([&](int64_t id, int type) {
    if (id == 2) {
      thrift.read_list(type, [&](int item) {
        Thrift::expect(item, Thrift::Struct);
        res.schema.push_back(read_schema_element(thrift));
      });
      return true;
    }
    if (id == 4) {
      thrift.read_list(type, [&](int item) {
        Thrift::expect(item, Thrift::Struct);
        RowGroup group;
        thrift.read_struct([&](int64_t field, int field_type) {
          if (field == 1) {
            thrift.read_list(field_type, [&](int chunk) {
              Thrift::expect(chunk, Thrift::Struct);
              group.columns.push_back(read_column_chunk(thrift));
            });
            return true;
          }
          if (field == 3) {
            group.num_rows = thrift.integer(field_type);
            return true;
          }
          return false;
        });
        res.row_groups.push_back(std::move(group));
      });
      return true;
    }
    if (id == 5) {
      thrift.read_list(type, [&](int item) {
        Thrift::expect(item, Thrift::Struct);
        std::string key, value;
        thrift.read_struct([&](int64_t field, int field_type) {
          if (field != 1 && field != 2)
            return false;
          (field == 1 ? key : value) = thrift.binary(field_type);
          return true;
        });
        if (key == "ARROW:schema")
          res.arrow_schema = std::move(value);
      });
      return true;
    }
    return false;
  });
  return res;
}

/// Lists the leaves of the schema in the order of the column chunks.
std::vector<Leaf> list_leaves(const std::vector<SchemaElement> &schema) {
  if (schema.empty() || schema[0].children < 0)
    fail("it has no schema.");
  std::vector<Leaf> leaves;
  size_t pos = 1;
  for (int64_t top = 0; top < schema[0].children; ++top) {
    int64_t remaining = 1;
    for (const size_t first = pos; remaining > 0; ++pos) {
      if (pos >= schema.size() || schema[pos].children < 0 ||
          schema[pos].children > static_cast<int64_t>(schema.size()))
        fail("the schema is invalid.");
      const SchemaElement &element = schema[pos];
      remaining += element.children - 1;
      if (element.physical < 0)
        continue; // a group
      Leaf leaf{element, pos != first || element.repetition == 2, static_cast<size_t>(top)};
      leaf.nested = leaf.nested || element.children > 0 || element.logical == Logical::Nested;
      leaf.element.name = schema[first].name;
      leaves.push_back(std::move(leaf));
    }
  }
  return leaves;
}

// -------------------------------------------- Arrow schema, only for the durations

/// Minimal access to a table of a FlatBuffers message, reading outside of it is an error.
class FlatTable {
public:
  FlatTable(std::string_view data, size_t position) : data_(data), position_(position) {}

  /// Returns the position of a field, 0 if it is missing.
  size_t field(size_t slot) const {
    const int64_t vtable = static_cast<int64_t>(position_) - read<int32_t>(position_);
    if (vtable < 0)
      fail("the Arrow schema is invalid.");
    const auto start = static_cast<size_t>(vtable);
    const size_t offset = 4 + 2 * slot;
    if (offset + 2 > read<uint16_t>(start))
      return 0;
    const size_t value = read<uint16_t>(start + offset);
    return value == 0 ? 0 : position_ + value;
  }
  template <typename T> T scalar(size_t slot, T missing) const {
    const size_t pos = field(slot);
    return pos == 0 ? missing : read<T>(pos);
  }
  /// Follows the reference stored at a position.
  size_t follow(size_t pos) const { return pos + read<uint32_t>(pos); }

  template <typename T> T read(size_t pos) const {
    if (pos > data_.size() || data_.size() - pos < sizeof(T))
      fail("the Arrow schema is invalid.");
    using U = std::make_unsigned_t<T>;
    return static_cast<T>(load<U>(reinterpret_cast<const uint8_t *>(data_.data()) + pos));
  }

private:
  std::string_view data_;
  size_t position_;
};

std::string decode_base64(std::string_view text) {
  std::string res;
  uint32_t buffer = 0;
  int bits = 0;
  for (char c : text) {
    uint32_t v = 0;
    if (c >= 'A' && c <= 'Z')
      v = static_cast<uint32_t>(c - 'A');
    else if (c >= 'a' && c <= 'z')
      v = static_cast<uint32_t>(c - 'a') + 26;
    else if (c >= '0' && c <= '9')
      v = static_cast<uint32_t>(c - '0') + 52;
    else if (c == '+' || c == '/')
      v = c == '+' ? 62 : 63;
    else if (c == '=')
      break;
    else
      fail("the Arrow schema is invalid.");
    buffer = (buffer << 6) | v;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      res.push_back(static_cast<char>((buffer >> bits) & 0xFF));
    }
  }
  return res;
}

/// Parquet has no duration: Arrow stores integers and its own schema aside.
void apply_arrow_durations(const std::string &encoded, std::vector<Leaf> *leaves) {
  if (encoded.empty())
    return;
  const std::string bytes = decode_base64(encoded);
  const FlatTable raw(bytes, 0);
  const size_t start = raw.read<uint32_t>(0) == 0xFFFFFFFFu ? 8 : 4;
  if (bytes.size() < start)
    fail("the Arrow schema is invalid.");
  const std::string_view data = std::string_view(bytes).substr(start);
  const FlatTable root(data, 0);
  const FlatTable message(data, root.follow(0));
  const size_t header = message.field(2);
  if (message.scalar<uint8_t>(1, 0) != 1 || header == 0) // 1 is a schema
    return;
  const FlatTable schema(data, message.follow(header));
  const size_t fields = schema.field(1);
  if (fields == 0)
    return;
  const size_t vector = schema.follow(fields);
  const uint32_t count = schema.read<uint32_t>(vector);
  for (auto &leaf : *leaves) {
    if (leaf.nested || leaf.element.physical != INT64 || leaf.top_level >= count)
      continue;
    const FlatTable field(data, schema.follow(vector + 4 + 4 * leaf.top_level));
    const size_t type = field.field(3);
    if (field.scalar<uint8_t>(2, 0) != 18 || type == 0) // 18 is a duration
      continue;
    const auto unit = FlatTable(data, field.follow(type)).scalar<int16_t>(0, 1);
    if (unit < 0 || unit > 3)
      fail("the Arrow schema is invalid.");
    static constexpr int64_t ns_per_tick[] = {1000000000, 1000000, 1000, 1};
    leaf.element.logical = Logical::Duration;
    leaf.element.ns_per_tick = ns_per_tick[unit];
  }
}

// ---------------------------------------------------------------- compression

void decompress_snappy(Cursor in, Bytes *out) {
  if (in.varint() != out->size())
    fail("a snappy page has an unexpected size.");
  size_t pos = 0;
  while (in.size() > 0) {
    const uint8_t tag = in.byte();
    size_t length = 0, offset = 0;
    if ((tag & 3) == 0) {
      length = tag >> 2;
      if (length >= 60) {
        const size_t extra = length - 59;
        const uint8_t *p = in.take(extra);
        length = 0;
        for (size_t i = 0; i < extra; ++i)
          length |= static_cast<size_t>(p[i]) << (8 * i);
      }
      ++length;
      if (length > out->size() - pos)
        fail("a snappy page is corrupted.");
      std::memcpy(out->data() + pos, in.take(length), length);
      pos += length;
      continue;
    }
    if ((tag & 3) == 1) {
      length = ((tag >> 2) & 7) + 4;
      offset = (static_cast<size_t>(tag >> 5) << 8) | in.byte();
    } else {
      length = (tag >> 2) + 1;
      offset = (tag & 3) == 2 ? load<uint16_t>(in.take(2)) : load<uint32_t>(in.take(4));
    }
    if (offset == 0 || offset > pos || length > out->size() - pos)
      fail("a snappy page is corrupted.");
    // The source may overlap the destination: it is a repetition.
    uint8_t *target = out->data() + pos;
    const uint8_t *source = target - offset;
    if (offset >= length)
      std::memcpy(target, source, length);
    else
      for (size_t i = 0; i < length; ++i)
        target[i] = source[i];
    pos += length;
  }
  if (pos != out->size())
    fail("a snappy page is truncated.");
}

void decompress_gzip(Cursor in, Bytes *out) {
  size_t pos = 0;
  const auto decoder = std::make_unique<tinfl_decompressor>();
  // A page may be made of several gzip members.
  while (in.size() > 0) {
    const uint8_t *header = in.take(10);
    if (header[0] != 0x1F || header[1] != 0x8B || header[2] != 8)
      fail("a gzip page is corrupted.");
    const int flags = header[3];
    if (flags & 4)
      in.take(load<uint16_t>(in.take(2)));
    for (int flag : {8, 16}) { // name and comment
      if (flags & flag)
        while (in.byte() != 0) {
        }
    }
    if (flags & 2)
      in.take(2);
    size_t consumed = in.size(), produced = out->size() - pos;
    Cursor body = in;
    tinfl_init(decoder.get());
    uint8_t empty = 0;
    uint8_t *begin = out->empty() ? &empty : out->data();
    const tinfl_status status =
        tinfl_decompress(decoder.get(), body.take(0), &consumed, begin, begin + pos, &produced,
                         TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    if (status != TINFL_STATUS_DONE)
      fail("a gzip page is corrupted.");
    in.take(consumed);
    const uint8_t *trailer = in.take(8);
    if (load<uint32_t>(trailer) != mz_crc32(MZ_CRC32_INIT, begin + pos, produced))
      fail("a gzip page is corrupted.");
    pos += produced;
  }
  if (pos != out->size())
    fail("a gzip page is truncated.");
}

const char *codec_name(int64_t codec) {
  static constexpr const char *names[] = {"UNCOMPRESSED", "SNAPPY", "GZIP", "LZO",
                                          "BROTLI",       "LZ4",    "ZSTD", "LZ4_RAW"};
  return codec >= 0 && codec < 8 ? names[codec] : "unknown";
}

Bytes decompress(int64_t codec, Cursor in, size_t size) {
  // Best ratio of every codec, checked before the allocation.
  const size_t ratio = codec == 1 ? 64 : (codec == 2 ? 1032 : (codec == 6 ? 65536 : 1));
  if (size / ratio > in.size())
    fail("a page has an invalid size.");
  Bytes out(size);
  if (size == 0)
    return out;
  const size_t n = in.size();
  switch (codec) {
  case 0:
    if (n != size)
      fail("a page has an invalid size.");
    std::memcpy(out.data(), in.take(n), n);
    break;
  case 1:
    decompress_snappy(in, &out);
    break;
  case 2:
    decompress_gzip(in, &out);
    break;
  default:
    if (ZSTD_decompress(out.data(), size, in.take(n), n) != size)
      fail("a zstd page is corrupted.");
  }
  return out;
}

// ------------------------------------------------------------------ encodings

[[noreturn]] void unsupported_encoding(int64_t encoding, const std::string &column) {
  static constexpr const char *names[] = {
      "PLAIN",          "GROUP_VAR_INT",       "PLAIN_DICTIONARY",        "RLE",
      "BIT_PACKED",     "DELTA_BINARY_PACKED", "DELTA_LENGTH_BYTE_ARRAY", "DELTA_BYTE_ARRAY",
      "RLE_DICTIONARY", "BYTE_STREAM_SPLIT"};
  fail("encoding " +
       (encoding >= 0 && encoding < 10 ? std::string(names[encoding]) : std::to_string(encoding)) +
       " of column '" + column + "' is not supported.");
}

/// Decodes *count* integers stored with the RLE / bit-packing hybrid encoding.
std::vector<uint32_t> read_hybrid(Cursor *in, int width, size_t count) {
  std::vector<uint32_t> res;
  if (width == 0) {
    res.resize(count);
    return res;
  }
  if (width > 32)
    fail("invalid bit width.");
  while (res.size() < count) {
    const uint64_t header = in->varint();
    const size_t missing = count - res.size();
    if ((header & 1) == 0) {
      const uint8_t *p = in->take(static_cast<size_t>((width + 7) / 8));
      uint32_t value = 0;
      for (int i = 0; i < (width + 7) / 8; ++i)
        value |= static_cast<uint32_t>(p[i]) << (8 * i);
      res.insert(res.end(), static_cast<size_t>(std::min<uint64_t>(header >> 1, missing)), value);
      continue;
    }
    // Groups of 8 values, the padding of the last one may be missing.
    const uint64_t groups = std::min<uint64_t>(header >> 1, in->size() / size_t(width) + 1);
    const size_t values = std::min<size_t>(static_cast<size_t>(groups) * 8, missing);
    const size_t bytes =
        std::min(static_cast<size_t>(groups) * static_cast<size_t>(width), in->size());
    if (bytes < (values * static_cast<size_t>(width) + 7) / 8)
      fail("a page is truncated.");
    const uint8_t *p = in->take(bytes);
    const uint64_t mask = (uint64_t{1} << width) - 1;
    uint64_t buffer = 0;
    int bits = 0;
    for (size_t i = 0; i < values; ++i) {
      while (bits < width) {
        buffer |= static_cast<uint64_t>(*p++) << bits;
        bits += 8;
      }
      res.push_back(static_cast<uint32_t>(buffer & mask));
      buffer >>= width;
      bits -= width;
    }
  }
  return res;
}

/// Values of a column: cells of a fixed width or strings.
struct Values {
  size_t width = 0; ///< bytes per value, 0 for strings
  Bytes fixed;
  std::vector<std::string> strings;

  size_t size() const { return width == 0 ? strings.size() : fixed.size() / width; }
  void append_missing() {
    if (width == 0)
      strings.emplace_back();
    else
      fixed.resize(fixed.size() + width);
  }
  void append(const Values &other, size_t i) {
    if (width == 0) {
      strings.push_back(other.strings[i]);
    } else {
      const auto start = other.fixed.begin() + static_cast<std::ptrdiff_t>(i * width);
      fixed.insert(fixed.end(), start, start + static_cast<std::ptrdiff_t>(width));
    }
  }
};

Values read_plain(Cursor in, const SchemaElement &element, size_t width, size_t count) {
  Values res;
  res.width = width;
  if (element.physical == BOOLEAN) {
    const uint8_t *p = in.take((count + 7) / 8);
    res.fixed.resize(count);
    for (size_t i = 0; i < count; ++i)
      res.fixed[i] = (p[i / 8] >> (i % 8)) & 1;
  } else if (width == 0) {
    if (count > in.size() / 4)
      fail("a page is truncated.");
    res.strings.reserve(count);
    for (size_t i = 0; i < count; ++i) {
      const size_t n = load<uint32_t>(in.take(4));
      res.strings.emplace_back(reinterpret_cast<const char *>(in.take(n)), n);
    }
  } else {
    if (count > in.size() / width)
      fail("a page is truncated.");
    const uint8_t *p = in.take(count * width);
    res.fixed.assign(p, p + count * width);
  }
  return res;
}

// --------------------------------------------------------------------- pages

struct PageHeader {
  int64_t type = -1;
  int64_t uncompressed_size = -1;
  int64_t compressed_size = -1;
  int64_t num_values = -1;
  int64_t encoding = -1;
  int64_t definition_encoding = 3;
  int64_t definition_size = 0;
  int64_t repetition_size = 0;
  bool is_compressed = true;
};

PageHeader read_page_header(Thrift &thrift) {
  PageHeader res;
  thrift.read_struct([&](int64_t id, int type) {
    if (id >= 1 && id <= 3) {
      (id == 1 ? res.type : (id == 2 ? res.uncompressed_size : res.compressed_size)) =
          thrift.integer(type);
      return true;
    }
    if (id != 5 && id != 7 && id != 8)
      return false;
    Thrift::expect(type, Thrift::Struct);
    thrift.read_struct([&](int64_t field, int field_type) {
      if (id == 8 && field == 7) {
        res.is_compressed = Thrift::boolean(field_type);
        return true;
      }
      int64_t *value = field == 1                   ? &res.num_values
                       : field == (id == 8 ? 4 : 2) ? &res.encoding
                       : id == 5 && field == 3      ? &res.definition_encoding
                       : id == 8 && field == 5      ? &res.definition_size
                       : id == 8 && field == 6      ? &res.repetition_size
                                                    : nullptr;
      if (value == nullptr)
        return false;
      *value = thrift.integer(field_type);
      return true;
    });
    return true;
  });
  if (res.uncompressed_size < 0 || res.compressed_size < 0 || res.definition_size < 0 ||
      res.repetition_size < 0 || (res.type != 1 && res.num_values < 0))
    fail("a page header is invalid.");
  return res;
}

/// Cells of a column, all row groups together.
struct ColumnData {
  Values values;
  std::vector<uint8_t> valid;
};

size_t cell_width(const SchemaElement &element) {
  static constexpr size_t widths[] = {1, 4, 8, 12, 4, 8, 0};
  if (element.physical < FIXED)
    return widths[element.physical];
  if (element.physical != FIXED || element.type_length <= 0 || element.type_length > (1 << 20))
    fail("column '" + element.name + "' has an invalid type.");
  return static_cast<size_t>(element.type_length);
}

void read_data_page(const PageHeader &header, Cursor page, const SchemaElement &element,
                    int64_t codec, const Values *dictionary, ColumnData *data) {
  const auto count = static_cast<size_t>(header.num_values);
  const auto uncompressed = static_cast<size_t>(header.uncompressed_size);
  const bool optional = element.repetition == 1;
  std::vector<uint32_t> levels;
  Bytes buffer;
  Cursor body;
  if (header.type == 0) {
    buffer = decompress(codec, page, uncompressed);
    body = Cursor(buffer.data(), buffer.size());
    if (optional) {
      if (header.definition_encoding != 3)
        unsupported_encoding(header.definition_encoding, element.name);
      Cursor encoded = body.split(load<uint32_t>(body.take(4)));
      levels = read_hybrid(&encoded, 1, count);
    }
  } else {
    // The levels of the second version are never compressed.
    page.take(static_cast<size_t>(header.repetition_size));
    Cursor encoded = page.split(static_cast<size_t>(header.definition_size));
    if (optional)
      levels = read_hybrid(&encoded, 1, count);
    const auto level_size = static_cast<size_t>(header.repetition_size + header.definition_size);
    if (uncompressed < level_size)
      fail("a page header is invalid.");
    buffer = decompress(header.is_compressed ? codec : 0, page, uncompressed - level_size);
    body = Cursor(buffer.data(), buffer.size());
  }
  const size_t present =
      optional ? static_cast<size_t>(std::count(levels.begin(), levels.end(), 1u)) : count;

  Values plain;
  std::vector<uint32_t> indices;
  const bool indexed = header.encoding == 2 || header.encoding == 8;
  if (indexed) {
    if (present > 0) {
      if (dictionary == nullptr)
        fail("column '" + element.name + "' has no dictionary.");
      const int width = body.byte();
      indices = read_hybrid(&body, width, present);
      for (uint32_t index : indices) {
        if (index >= dictionary->size())
          fail("column '" + element.name + "' has an invalid dictionary index.");
      }
    }
  } else if (header.encoding == 0) {
    plain = read_plain(body, element, data->values.width, present);
  } else if (header.encoding == 3 && element.physical == BOOLEAN) {
    plain.width = 1;
    if (present > 0) {
      Cursor encoded = body.split(load<uint32_t>(body.take(4)));
      for (uint32_t v : read_hybrid(&encoded, 1, present))
        plain.fixed.push_back(static_cast<uint8_t>(v));
    }
  } else {
    unsupported_encoding(header.encoding, element.name);
  }

  size_t next = 0;
  for (size_t i = 0; i < count; ++i) {
    const bool valid = !optional || levels[i] == 1;
    data->valid.push_back(valid ? 1 : 0);
    if (!valid) {
      data->values.append_missing();
    } else if (indexed) {
      data->values.append(*dictionary, indices[next++]);
    } else if (data->values.width == 0) {
      data->values.strings.push_back(std::move(plain.strings[next++]));
    } else {
      data->values.append(plain, next++);
    }
  }
}

void read_chunk(std::string_view content, const ColumnChunk &chunk, const RowGroup &group,
                const SchemaElement &element, ColumnData *data) {
  const std::string name = "column '" + element.name + "'";
  if (chunk.encrypted)
    fail(name + " is encrypted.");
  if (chunk.external)
    fail(name + " is stored in another file.");
  if (!chunk.has_metadata || chunk.physical != element.physical)
    fail(name + " has invalid metadata.");
  if (chunk.codec != 0 && chunk.codec != 1 && chunk.codec != 2 && chunk.codec != 6)
    fail("compression codec " + std::string(codec_name(chunk.codec)) + " of " + name +
         " is not supported.");
  if (chunk.num_values != group.num_rows)
    fail(name + " does not have one value per row.");
  const auto size = static_cast<int64_t>(content.size());
  int64_t start = chunk.data_offset;
  if (chunk.dictionary_offset > 0)
    start = std::min(start, chunk.dictionary_offset);
  if (start < 0 || start > size || chunk.compressed_size < 0 ||
      chunk.compressed_size > size - start)
    fail(name + " is outside of the file.");
  Cursor cursor(reinterpret_cast<const uint8_t *>(content.data()) + start,
                static_cast<size_t>(chunk.compressed_size));

  std::unique_ptr<Values> dictionary;
  int64_t remaining = chunk.num_values;
  while (remaining > 0) {
    Thrift thrift(cursor);
    const PageHeader header = read_page_header(thrift);
    cursor.take(cursor.size() - thrift.remaining());
    Cursor page = cursor.split(static_cast<size_t>(header.compressed_size));
    if (header.type == 2) {
      if (header.encoding != 0 && header.encoding != 2)
        unsupported_encoding(header.encoding, element.name);
      const Bytes buffer =
          decompress(chunk.codec, page, static_cast<size_t>(header.uncompressed_size));
      dictionary = std::make_unique<Values>(read_plain(Cursor(buffer.data(), buffer.size()),
                                                       element, data->values.width,
                                                       static_cast<size_t>(header.num_values)));
    } else if (header.type == 0 || header.type == 3) {
      if (header.num_values > remaining)
        fail(name + " has too many values.");
      remaining -= header.num_values;
      read_data_page(header, page, element, chunk.codec, dictionary.get(), data);
    }
  }
}

// ---------------------------------------------------------------- conversions

/// Applies a function to the valid cells, returns integers.
template <typename F> std::vector<int64_t> convert_integers(const ColumnData &data, F convert) {
  std::vector<int64_t> res(data.valid.size(), 0);
  for (size_t i = 0; i < res.size(); ++i) {
    if (data.valid[i])
      res[i] = convert(data.values.fixed.data() + i * data.values.width);
  }
  return res;
}

/// Stores the cells of a numeric column with a native type.
template <typename T, typename F>
ColumnBlock convert_numeric(ColumnType type, ColumnData data, F convert) {
  Bytes bytes(data.valid.size() * sizeof(T));
  for (size_t i = 0; i < data.valid.size(); ++i) {
    const T value = data.valid[i]
                        ? static_cast<T>(convert(data.values.fixed.data() + i * data.values.width))
                        : T{};
    std::memcpy(bytes.data() + i * sizeof(T), &value, sizeof(T));
  }
  return ColumnBlock::from_numeric(type, std::move(bytes), std::move(data.valid));
}

template <typename T> int64_t load_signed(const uint8_t *p) {
  return static_cast<std::make_signed_t<T>>(load<T>(p));
}

/// Converts a big-endian two's complement integer times 10^-scale, correctly rounded.
double decimal_to_double(Bytes digits, int64_t scale) {
  const bool negative = !digits.empty() && (digits[0] & 0x80) != 0;
  if (negative) {
    int carry = 1;
    for (size_t i = digits.size(); i-- > 0;) {
      const int v = (~digits[i] & 0xFF) + carry;
      digits[i] = static_cast<uint8_t>(v & 0xFF);
      carry = v >> 8;
    }
  }
  std::string text;
  size_t first = 0;
  while (true) {
    while (first < digits.size() && digits[first] == 0)
      ++first;
    if (first == digits.size())
      break;
    int rest = 0;
    for (size_t i = first; i < digits.size(); ++i) {
      const int v = rest * 256 + digits[i];
      digits[i] = static_cast<uint8_t>(v / 10);
      rest = v % 10;
    }
    text.push_back(static_cast<char>('0' + rest));
  }
  if (text.empty())
    return 0;
  if (negative)
    text.push_back('-');
  std::reverse(text.begin(), text.end());
  double res = 0;
  if (!parse_double(text + "e" + std::to_string(-scale), &res))
    fail("a decimal is out of range.");
  return res;
}

ColumnBlock convert_decimals(const ColumnData &data, const SchemaElement &element) {
  // Wider decimals do not exist in practice (precision 76), the conversion is quadratic.
  if (element.scale < 0 || element.scale > 1000 || data.values.width > 64)
    fail("column '" + element.name + "' has an invalid decimal type.");
  std::vector<double> res(data.valid.size(), std::nan(""));
  for (size_t i = 0; i < res.size(); ++i) {
    if (!data.valid[i])
      continue;
    if (element.physical == BYTE_ARRAY) {
      const std::string &text = data.values.strings[i];
      if (text.size() > 64)
        fail("column '" + element.name + "' has an invalid decimal.");
      res[i] = decimal_to_double(Bytes(text.begin(), text.end()), element.scale);
      continue;
    }
    const uint8_t *p = data.values.fixed.data() + i * data.values.width;
    Bytes digits(p, p + data.values.width);
    if (element.physical != FIXED)
      std::reverse(digits.begin(), digits.end());
    res[i] = decimal_to_double(std::move(digits), element.scale);
  }
  return ColumnBlock::from_doubles(std::move(res));
}

ColumnBlock convert_strings(ColumnData data, const SchemaElement &element) {
  std::vector<std::string> res = std::move(data.values.strings);
  if (element.physical == FIXED) {
    const auto *p = reinterpret_cast<const char *>(data.values.fixed.data());
    res.resize(data.valid.size());
    for (size_t i = 0; i < res.size(); ++i) {
      if (data.valid[i])
        res[i].assign(p + i * data.values.width, data.values.width);
    }
  }
  if (element.logical == Logical::Uuid) {
    static constexpr char hexa[] = "0123456789abcdef";
    for (auto &text : res) {
      std::string uuid;
      for (size_t i = 0; i < text.size(); ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10)
          uuid.push_back('-');
        const auto c = static_cast<unsigned char>(text[i]);
        uuid.push_back(hexa[c >> 4]);
        uuid.push_back(hexa[c & 15]);
      }
      text = std::move(uuid);
    }
  }
  for (const auto &text : res) {
    if (!detail::is_utf8(text))
      fail("column '" + element.name + "' has binary values, they are not supported.");
  }
  return ColumnBlock::from_strings(std::move(res), std::move(data.valid));
}

ColumnBlock convert_integer_column(ColumnData data, const SchemaElement &element) {
  const bool wide = element.physical == INT64;
  const int64_t bits = element.bits == 0 ? (wide ? 64 : 32) : element.bits;
  const auto value = [wide](const uint8_t *p) {
    return wide ? load_signed<uint64_t>(p) : load_signed<uint32_t>(p);
  };
  if (bits == 8)
    return element.is_signed ? convert_numeric<int8_t>(ColumnType::Int8, std::move(data), value)
                             : convert_numeric<uint8_t>(ColumnType::UInt8, std::move(data), value);
  if (bits == 16)
    return element.is_signed
               ? convert_numeric<int16_t>(ColumnType::Int16, std::move(data), value)
               : convert_numeric<uint16_t>(ColumnType::UInt16, std::move(data), value);
  if (bits == 32)
    return element.is_signed
               ? convert_numeric<int32_t>(ColumnType::Int32, std::move(data), value)
               : convert_numeric<uint32_t>(ColumnType::UInt32, std::move(data), value);
  if (bits != 64)
    fail("column '" + element.name + "' has an invalid integer type.");
  if (!element.is_signed)
    return convert_numeric<uint64_t>(ColumnType::UInt64, std::move(data), value);
  auto ints = convert_integers(data, value);
  return ColumnBlock::from_int64(std::move(ints), std::move(data.valid));
}

ColumnBlock convert_int96(ColumnData data, const std::string &name) {
  auto ns = convert_integers(data, [&](const uint8_t *p) {
    constexpr int64_t ns_per_second = 1000000000, seconds_per_day = 86400;
    const int64_t in_day = load_signed<uint64_t>(p);
    const int64_t days = int64_t{load<uint32_t>(p + 8)} - 2440588; // Julian day of 1970-01-01
    if (in_day < 0 || in_day >= seconds_per_day * ns_per_second || days < -200000 || days > 200000)
      fail("column '" + name + "' has an invalid timestamp.");
    int64_t res = 0;
    if (!detail::combine_nanoseconds(days * seconds_per_day + in_day / ns_per_second,
                                     in_day % ns_per_second, &res))
      fail("column '" + name +
           "' has a timestamp which does not fit into 64-bit nanoseconds (years 1677 to 2262).");
    return res;
  });
  return ColumnBlock::from_timestamps(std::move(ns), std::move(data.valid));
}

ColumnBlock convert_column(ColumnData data, const SchemaElement &element) {
  const int64_t physical = element.physical;
  const bool integer = physical == INT32 || physical == INT64;
  const auto require = [&](bool condition) {
    if (!condition)
      fail("column '" + element.name + "' has an invalid type.");
  };
  const auto ticks = [&](int64_t ns_per_tick) {
    require(integer);
    return convert_integers(data, [&, ns_per_tick](const uint8_t *p) {
      const int64_t v = physical == INT64 ? load_signed<uint64_t>(p) : load_signed<uint32_t>(p);
      return detail::to_nanoseconds(v, ns_per_tick, element.name);
    });
  };
  switch (element.logical) {
  case Logical::Null:
    require(std::find(data.valid.begin(), data.valid.end(), 1) == data.valid.end());
    return ColumnBlock(ColumnType::Float64, data.valid.size());
  case Logical::Date: {
    auto ns = ticks(86400000000000);
    return ColumnBlock::from_timestamps(std::move(ns), std::move(data.valid));
  }
  case Logical::Timestamp: {
    auto ns = ticks(element.ns_per_tick);
    return ColumnBlock::from_timestamps(std::move(ns), std::move(data.valid));
  }
  case Logical::Time:
  case Logical::Duration: {
    auto ns = ticks(element.ns_per_tick);
    return ColumnBlock::from_durations(std::move(ns), std::move(data.valid));
  }
  case Logical::Interval: {
    require(physical == FIXED && data.values.width == 12);
    auto ns = convert_integers(data, [&](const uint8_t *p) {
      if (load<uint32_t>(p) != 0)
        fail("column '" + element.name +
             "' has an interval in months, it cannot be converted into a duration.");
      return detail::to_nanoseconds(
          int64_t{load<uint32_t>(p + 4)} * 86400000 + load<uint32_t>(p + 8), 1000000, element.name);
    });
    return ColumnBlock::from_durations(std::move(ns), std::move(data.valid));
  }
  case Logical::Decimal:
    require(integer || physical == FIXED || physical == BYTE_ARRAY);
    return convert_decimals(data, element);
  case Logical::Float16:
    require(physical == FIXED && data.values.width == 2);
    return convert_numeric<uint16_t>(ColumnType::Float16, std::move(data), load<uint16_t>);
  case Logical::Uuid:
    require(physical == FIXED && data.values.width == 16);
    return convert_strings(std::move(data), element);
  default:
    break;
  }
  switch (physical) {
  case BOOLEAN:
    return convert_numeric<uint8_t>(ColumnType::Bool, std::move(data), load<uint8_t>);
  case INT32:
  case INT64:
    return convert_integer_column(std::move(data), element);
  case INT96:
    return convert_int96(std::move(data), element.name);
  case FLOAT:
    return convert_numeric<uint32_t>(ColumnType::Float32, std::move(data), load<uint32_t>);
  case DOUBLE:
    return convert_numeric<uint64_t>(ColumnType::Float64, std::move(data), load<uint64_t>);
  default:
    return convert_strings(std::move(data), element);
  }
}

} // namespace

namespace detail {

Table read_parquet(std::string_view content, const std::vector<std::string> &columns,
                   int64_t max_rows) {
  if (content.size() >= 4 && content.ends_with("PARE"))
    fail("it is encrypted.");
  if (content.size() < 12 || !content.starts_with("PAR1") || !content.ends_with("PAR1"))
    fail("it does not start and end with 'PAR1', it may be truncated.");
  const auto *data = reinterpret_cast<const uint8_t *>(content.data());
  const size_t footer_size = load<uint32_t>(data + content.size() - 8);
  if (footer_size > content.size() - 12)
    fail("the size of its footer is invalid.");
  const FileMetadata metadata =
      read_file_metadata(Cursor(data + content.size() - 8 - footer_size, footer_size));
  auto leaves = list_leaves(metadata.schema);
  apply_arrow_durations(metadata.arrow_schema, &leaves);

  int64_t n_rows = 0;
  for (const auto &group : metadata.row_groups) {
    if (group.columns.size() != leaves.size() || group.num_rows < 0)
      fail("a row group is invalid.");
    if (group.num_rows > max_rows - n_rows)
      fail("it has too many rows.");
    n_rows += group.num_rows;
  }

  // Names of the top-level columns; a nested column is only an error if it is read.
  ColumnNames unique;
  std::vector<std::pair<std::string, size_t>> names; // first leaf of every column
  for (size_t i = 0; i < leaves.size(); ++i) {
    if (i == 0 || leaves[i].top_level != leaves[i - 1].top_level)
      names.emplace_back(unique.add(leaves[i].element.name, leaves[i].top_level), i);
  }
  std::vector<std::pair<std::string, size_t>> selected;
  std::unordered_set<std::string> requested;
  for (const auto &name : columns) {
    const auto it = std::find_if(names.begin(), names.end(),
                                 [&](const auto &item) { return item.first == name; });
    if (it == names.end())
      fail("there is no column '" + name + "'.");
    if (!requested.insert(name).second)
      fail("column '" + name + "' is requested twice.");
    selected.push_back(*it);
  }
  if (columns.empty())
    selected = names;
  for (const auto &[name, index] : selected) {
    if (leaves[index].nested)
      fail("column '" + name + "' is nested (list, map or struct), it is not supported.");
  }

  Table table;
  for (const auto &[name, index] : selected) {
    const SchemaElement &element = leaves[index].element;
    if (element.repetition != 0 && element.repetition != 1)
      fail("column '" + name + "' has an invalid type.");
    ColumnData cells;
    cells.values.width = cell_width(element);
    for (const auto &group : metadata.row_groups)
      read_chunk(content, group.columns[index], group, element, &cells);
    table.add_column(name, convert_column(std::move(cells), element));
  }
  return table;
}

} // namespace detail

} // namespace data_cube

#else

namespace data_cube::detail {

Table read_parquet(std::string_view, const std::vector<std::string> &, int64_t) {
  throw std::invalid_argument("data-cube was built without the Parquet reader, "
                              "see option DATA_CUBE_WITH_PARQUET.");
}

} // namespace data_cube::detail

#endif

namespace data_cube {

Table read_parquet_bytes(std::string_view content, const std::vector<std::string> &columns) {
  return detail::read_parquet(content, columns, std::numeric_limits<int64_t>::max());
}

Table read_parquet(const std::string &path, const std::vector<std::string> &columns) {
  return read_parquet_bytes(detail::read_file(path), columns);
}

} // namespace data_cube
