/**
 * @file read_excel.cc
 * @brief Reader for Excel workbooks: a zip archive (miniz) of XML documents.
 */
#include <stdexcept>
#include <string>

#include "cube_core/detail/reader_helpers.h"
#include "cube_core/readers.h"

#ifdef DATA_CUBE_WITH_EXCEL

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "miniz.h"

namespace data_cube {

namespace {

[[noreturn]] void fail(const std::string &message) {
  throw std::invalid_argument("Unable to read the Excel file: " + message);
}

// ------------------------------------------------------------------ zip archive

class Archive {
public:
  explicit Archive(std::string_view content) {
    if (content.starts_with("\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1"))
      fail("it is either a legacy .xls file or protected by a password, "
           "neither is supported.");
    if (!mz_zip_reader_init_mem(&zip_, content.data(), content.size(), 0))
      fail("this is not a zip archive.");
  }
  ~Archive() { mz_zip_reader_end(&zip_); }
  Archive(const Archive &) = delete;
  Archive &operator=(const Archive &) = delete;

  /// Returns the content of a part, nothing if the archive does not contain it.
  std::optional<std::string> read(const std::string &name) {
    mz_uint32 index = 0;
    mz_zip_archive_file_stat stat;
    if (!mz_zip_reader_locate_file_v2(&zip_, name.c_str(), nullptr, 0, &index))
      return std::nullopt;
    if (!mz_zip_reader_file_stat(&zip_, index, &stat))
      fail("the zip entry '" + name + "' is invalid.");
    if (stat.m_is_encrypted)
      fail("the zip entry '" + name + "' is encrypted.");
    // Deflate never expands more than 1032 times: checked before the allocation.
    if (stat.m_uncomp_size / 1032 > stat.m_comp_size + 1)
      fail("the zip entry '" + name + "' has an invalid size.");
    std::string res(static_cast<size_t>(stat.m_uncomp_size), '\0');
    if (!mz_zip_reader_extract_to_mem(&zip_, index, res.data(), res.size(), 0))
      fail("the zip entry '" + name +
           "' cannot be extracted: " + mz_zip_get_error_string(mz_zip_get_last_error(&zip_)) + ".");
    if (!detail::is_utf8(res))
      fail("'" + name + "' is not encoded in UTF-8.");
    return res;
  }

private:
  mz_zip_archive zip_{};
};

// -------------------------------------------------------------------------- XML

std::string_view local_name(std::string_view name) {
  const size_t colon = name.find(':');
  return colon == std::string_view::npos ? name : name.substr(colon + 1);
}

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

/// Replaces entities and normalizes ends of line.
std::string unescape(std::string_view text) {
  std::string res;
  res.reserve(text.size());
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '\r') {
      if (i + 1 >= text.size() || text[i + 1] != '\n')
        res.push_back('\n');
      continue;
    }
    if (text[i] != '&') {
      res.push_back(text[i]);
      continue;
    }
    const size_t end = text.find(';', i);
    if (end == std::string_view::npos)
      fail("an XML entity is not terminated.");
    const std::string_view name = text.substr(i + 1, end - i - 1);
    if (name == "amp") {
      res.push_back('&');
    } else if (name == "lt") {
      res.push_back('<');
    } else if (name == "gt") {
      res.push_back('>');
    } else if (name == "quot") {
      res.push_back('"');
    } else if (name == "apos") {
      res.push_back('\'');
    } else {
      const bool hexa = name.starts_with("#x");
      const std::string_view digits = name.substr(std::min<size_t>(hexa ? 2 : 1, name.size()));
      uint32_t code = 0;
      const auto [ptr, ec] =
          std::from_chars(digits.data(), digits.data() + digits.size(), code, hexa ? 16 : 10);
      if (!name.starts_with("#") || digits.empty() || ec != std::errc() ||
          ptr != digits.data() + digits.size())
        fail("unknown XML entity.");
      detail::append_utf8(&res, code);
    }
    i = end;
  }
  return res;
}

/// Pull parser for the subset of XML used by workbooks: no document type.
/// It checks every element is closed so that a truncated document is not read partially.
class XmlReader {
public:
  enum class Event { Start, End, Text, Eof };

  explicit XmlReader(std::string_view document) : doc_(document) {
    if (doc_.starts_with("\xEF\xBB\xBF"))
      doc_.remove_prefix(3);
  }

  Event next() {
    if (self_closed_) {
      self_closed_ = false;
      open_.pop_back();
      return Event::End;
    }
    while (pos_ < doc_.size()) {
      if (doc_[pos_] != '<') {
        const size_t end = std::min(doc_.find('<', pos_), doc_.size());
        text_ = unescape(doc_.substr(pos_, end - pos_));
        pos_ = end;
        return Event::Text;
      }
      const std::string_view rest = doc_.substr(pos_);
      if (rest.starts_with("<!--")) {
        skip_after("-->", 4);
      } else if (rest.starts_with("<![CDATA[")) {
        const size_t start = pos_ + 9;
        skip_after("]]>", 9);
        text_ = std::string(doc_.substr(start, pos_ - 3 - start));
        return Event::Text;
      } else if (rest.starts_with("<?")) {
        skip_after("?>", 2);
      } else if (rest.starts_with("<!")) {
        fail("XML document types are not supported.");
      } else if (rest.starts_with("</")) {
        const size_t start = pos_ + 2;
        skip_after(">", 2);
        std::string_view name = doc_.substr(start, pos_ - 1 - start);
        while (!name.empty() && is_space(name.back()))
          name.remove_suffix(1);
        name_ = local_name(name);
        if (open_.empty() || open_.back() != name_)
          fail("an XML document is invalid: '</" + std::string(name_) + ">' does not close " +
               (open_.empty() ? std::string("any element")
                              : "'<" + std::string(open_.back()) + ">'") +
               ".");
        open_.pop_back();
        return Event::End;
      } else {
        if (has_root_ && open_.empty())
          fail("an XML document has more than one root element.");
        has_root_ = true;
        return start_tag();
      }
    }
    if (!has_root_ || !open_.empty())
      fail("an XML document is truncated.");
    return Event::Eof;
  }

  /// Name of the current element without its namespace.
  std::string_view name() const { return name_; }
  const std::string &text() const { return text_; }

  /// Returns an attribute of the last started element, *name* has no namespace.
  std::optional<std::string> attribute(std::string_view name) const {
    for (const auto &[key, value] : attributes_) {
      if (key == name)
        return unescape(value);
    }
    return std::nullopt;
  }

private:
  void skip_after(std::string_view token, size_t offset) {
    const size_t end = doc_.find(token, pos_ + offset);
    if (end == std::string_view::npos)
      fail("an XML document is truncated.");
    pos_ = end + token.size();
  }

  char peek() const {
    if (pos_ >= doc_.size())
      fail("an XML document is truncated.");
    return doc_[pos_];
  }

  void skip_spaces() {
    while (is_space(peek()))
      ++pos_;
  }

  std::string_view read_name() {
    const size_t start = pos_;
    for (char c = peek(); !is_space(c) && c != '>' && c != '/' && c != '='; c = peek())
      ++pos_;
    if (pos_ == start)
      fail("an XML document is invalid.");
    return local_name(doc_.substr(start, pos_ - start));
  }

  Event start_tag() {
    ++pos_;
    name_ = read_name();
    open_.push_back(name_);
    attributes_.clear();
    while (true) {
      skip_spaces();
      if (peek() == '>') {
        ++pos_;
        return Event::Start;
      }
      if (peek() == '/') {
        ++pos_;
        if (peek() != '>')
          fail("an XML document is invalid.");
        ++pos_;
        self_closed_ = true;
        return Event::Start;
      }
      const std::string_view key = read_name();
      skip_spaces();
      if (peek() != '=')
        fail("an XML attribute has no value.");
      ++pos_;
      skip_spaces();
      const char quote = peek();
      if (quote != '"' && quote != '\'')
        fail("an XML attribute is not quoted.");
      const size_t start = ++pos_;
      const size_t end = doc_.find(quote, start);
      if (end == std::string_view::npos)
        fail("an XML document is truncated.");
      attributes_.emplace_back(key, doc_.substr(start, end - start));
      pos_ = end + 1;
    }
  }

  std::string_view doc_;
  size_t pos_ = 0;
  bool self_closed_ = false;
  bool has_root_ = false;
  std::vector<std::string_view> open_;
  std::string_view name_;
  std::string text_;
  std::vector<std::pair<std::string_view, std::string_view>> attributes_;
};

using Event = XmlReader::Event;

// -------------------------------------------------------------------- workbook

struct Relationship {
  std::string type;
  std::string target;
};

/// Resolves the target of a relationship against the folder of its source.
std::string resolve(const std::string &source, const std::string &target) {
  const std::string path =
      target.starts_with("/") ? target : source.substr(0, source.rfind('/') + 1) + target;
  std::vector<std::string> parts;
  for (size_t start = 0; start <= path.size();) {
    const size_t end = std::min(path.find('/', start), path.size());
    const std::string part = path.substr(start, end - start);
    if (part == ".." && !parts.empty())
      parts.pop_back();
    else if (!part.empty() && part != "." && part != "..")
      parts.push_back(part);
    start = end + 1;
  }
  std::string res;
  for (const auto &part : parts)
    res += (res.empty() ? "" : "/") + part;
  return res;
}

/// Returns the relationships of a part by id.
std::map<std::string, Relationship> read_relationships(Archive &archive, const std::string &part) {
  std::map<std::string, Relationship> res;
  const size_t name = part.rfind('/') + 1; // 0 if there is no folder
  const auto doc = archive.read(part.substr(0, name) + "_rels/" + part.substr(name) + ".rels");
  if (!doc)
    return res;
  XmlReader xml(*doc);
  for (Event e = xml.next(); e != Event::Eof; e = xml.next()) {
    if (e != Event::Start || xml.name() != "Relationship")
      continue;
    // Transitional and strict workbooks only share the end of the type.
    std::string type = xml.attribute("Type").value_or("");
    type = type.substr(type.rfind('/') + 1);
    res[xml.attribute("Id").value_or("")] = {type,
                                             resolve(part, xml.attribute("Target").value_or(""))};
  }
  return res;
}

/// Reads the UTF-16 code unit Excel escapes as _xHHHH_ at a position.
std::optional<uint32_t> escaped_unit(std::string_view text, size_t pos) {
  uint32_t unit = 0;
  if (pos + 7 > text.size() || text.substr(pos, 2) != "_x" || text[pos + 6] != '_')
    return std::nullopt;
  const char *digits = text.data() + pos + 2;
  if (std::from_chars(digits, digits + 4, unit, 16).ptr != digits + 4)
    return std::nullopt;
  return unit;
}

/// Decodes the characters Excel escapes as _xHHHH_.
std::string decode_escapes(std::string text) {
  size_t pos = text.find("_x");
  if (pos == std::string::npos)
    return text;
  std::string res;
  size_t start = 0;
  for (; pos != std::string::npos; pos = text.find("_x", pos)) {
    const auto unit = escaped_unit(text, pos);
    if (!unit) {
      ++pos;
      continue;
    }
    res.append(text, start, pos - start);
    pos += 7;
    uint32_t code = *unit;
    if (code >= 0xD800 && code < 0xDC00) { // first half of a surrogate pair
      const auto low = escaped_unit(text, pos);
      if (low && *low >= 0xDC00 && *low < 0xE000) {
        code = 0x10000 + ((code - 0xD800) << 10) + (*low - 0xDC00);
        pos += 7;
      }
    }
    detail::append_utf8(&res, code);
    start = pos;
  }
  res.append(text, start);
  return res;
}

/// Reads the text of a rich string until the end of *element*, phonetics excluded.
std::string read_rich_text(XmlReader &xml, std::string_view element) {
  std::string res;
  bool in_text = false;
  int phonetic = 0;
  for (Event e = xml.next(); e != Event::Eof; e = xml.next()) {
    if (e == Event::Text) {
      if (in_text && phonetic == 0)
        res += xml.text();
      continue;
    }
    if (e == Event::End && xml.name() == element)
      break;
    if (xml.name() == "t")
      in_text = e == Event::Start;
    else if (xml.name() == "rPh")
      phonetic += e == Event::Start ? 1 : -1;
  }
  return decode_escapes(std::move(res));
}

std::vector<std::string> read_shared_strings(const std::string &doc) {
  std::vector<std::string> res;
  XmlReader xml(doc);
  for (Event e = xml.next(); e != Event::Eof; e = xml.next()) {
    if (e == Event::Start && xml.name() == "si")
      res.push_back(read_rich_text(xml, "si"));
  }
  return res;
}

enum class NumberKind : uint8_t { Number, Date, Time, Elapsed };

NumberKind kind_of_builtin(int64_t id) {
  if ((id >= 14 && id <= 17) || id == 22 || (id >= 27 && id <= 31) || id == 36 ||
      (id >= 50 && id <= 54) || id == 57 || id == 58)
    return NumberKind::Date;
  if ((id >= 18 && id <= 21) || (id >= 32 && id <= 35) || id == 45 || id == 47 || id == 55 ||
      id == 56)
    return NumberKind::Time;
  return id == 46 ? NumberKind::Elapsed : NumberKind::Number;
}

/// Finds out what a format such as ``yyyy-mm-dd`` or ``[h]:mm:ss`` displays.
NumberKind kind_of_format(const std::string &format) {
  bool date = false, time = false, month = false;
  for (size_t i = 0; i < format.size() && format[i] != ';'; ++i) {
    char c = format[i];
    if (c >= 'A' && c <= 'Z')
      c = static_cast<char>(c + 32);
    if (c == '\\' || c == '_' || c == '*') {
      ++i;
    } else if (c == '"' || c == '[') {
      const size_t end = format.find(c == '"' ? '"' : ']', i + 1);
      if (end == std::string::npos)
        break;
      const std::string inside = format.substr(i + 1, end - i - 1);
      if (c == '[' && !inside.empty() &&
          (inside.find_first_not_of("hH") == std::string::npos ||
           inside.find_first_not_of("mM") == std::string::npos ||
           inside.find_first_not_of("sS") == std::string::npos))
        return NumberKind::Elapsed;
      i = end;
    } else if (c == 'y' || c == 'd') {
      date = true;
    } else if (c == 'h' || c == 's') {
      time = true;
    } else if (c == 'm') {
      month = true; // or minutes, but only next to hours or seconds
    }
  }
  if (date || (month && !time))
    return NumberKind::Date;
  return time ? NumberKind::Time : NumberKind::Number;
}

int64_t to_integer(const std::string &text, const char *what) {
  int64_t res = 0;
  if (!parse_int64(text, &res))
    fail("invalid " + std::string(what) + " '" + text + "'.");
  return res;
}

/// Returns what every cell style displays.
std::vector<NumberKind> read_styles(const std::string &doc) {
  std::map<int64_t, NumberKind> formats;
  std::vector<int64_t> cells;
  bool in_cells = false;
  XmlReader xml(doc);
  for (Event e = xml.next(); e != Event::Eof; e = xml.next()) {
    if (e == Event::Text)
      continue;
    if (xml.name() == "cellXfs") {
      in_cells = e == Event::Start;
    } else if (e == Event::Start && xml.name() == "numFmt") {
      // The first definition wins: differential styles come after and may reuse an id.
      formats.emplace(to_integer(xml.attribute("numFmtId").value_or("0"), "number format"),
                      kind_of_format(xml.attribute("formatCode").value_or("")));
    } else if (e == Event::Start && in_cells && xml.name() == "xf") {
      cells.push_back(to_integer(xml.attribute("numFmtId").value_or("0"), "number format"));
    }
  }
  std::vector<NumberKind> res;
  res.reserve(cells.size());
  for (int64_t id : cells) {
    const auto it = formats.find(id);
    res.push_back(it == formats.end() ? kind_of_builtin(id) : it->second);
  }
  return res;
}

struct Cell {
  uint32_t row;
  uint32_t column;
  Value value;
};

/// What is needed to convert the cells of a sheet.
struct Workbook {
  std::vector<std::string> strings;
  std::vector<NumberKind> styles;
  bool date1904 = false;
};

Value convert_number(double serial, NumberKind kind, bool date1904, const std::string &where) {
  constexpr int64_t ms_per_day = 86400000;
  if (!(std::fabs(serial) < 1e8))
    fail("cell " + where + " has a date or duration out of range.");
  const int64_t ms = std::llround(serial * static_cast<double>(ms_per_day));
  if (kind == NumberKind::Elapsed || (kind == NumberKind::Time && serial < 1))
    return Duration(detail::to_nanoseconds(ms, 1000000, where));
  // Excel believes 1900 is a leap year: serials are shifted before March 1900.
  const int64_t epoch = date1904 ? -24107 : (serial < 60 ? -25568 : -25569);
  return Timestamp(detail::to_nanoseconds(ms + epoch * ms_per_day, 1000000, where));
}

Value convert_cell(const std::string &type, std::string text, NumberKind kind, const Workbook &book,
                   const std::string &where) {
  if (type == "s") {
    if (text.empty())
      return {};
    const int64_t index = to_integer(text, "shared string");
    if (index < 0 || static_cast<size_t>(index) >= book.strings.size())
      fail("shared string " + std::to_string(index) + " does not exist.");
    text = book.strings[static_cast<size_t>(index)];
  }
  if (text.empty() || type == "e")
    return {};
  if (type == "s" || type == "inlineStr")
    return text;
  if (type == "str")
    return decode_escapes(std::move(text));
  if (type == "b")
    return text == "1" || text == "true";
  if (type == "d") {
    int64_t ns = 0;
    if (!parse_timestamp(text, &ns))
      fail("cell " + where + " has an invalid date '" + text + "'.");
    return Timestamp(ns);
  }
  int64_t integer = 0;
  if (kind == NumberKind::Number && parse_int64(text, &integer))
    return integer;
  double number = 0;
  if (!parse_double(text, &number))
    fail("cell " + where + " has an invalid number '" + text + "'.");
  if (kind == NumberKind::Number)
    return number;
  return convert_number(number, kind, book.date1904, where);
}

constexpr uint32_t kMaxRows = 1048576, kMaxColumns = 16384;

/// Parses a reference such as ``B12`` into 1-based positions.
void parse_reference(const std::string &reference, uint32_t *row, uint32_t *column) {
  size_t pos = 0;
  uint32_t c = 0;
  for (; pos < reference.size() && pos < 4 && reference[pos] >= 'A' && reference[pos] <= 'Z'; ++pos)
    c = c * 26 + static_cast<uint32_t>(reference[pos] - 'A' + 1);
  int64_t r = 0;
  if (c == 0 || c > kMaxColumns || !parse_int64(std::string_view(reference).substr(pos), &r) ||
      r < 1 || r > kMaxRows)
    fail("invalid cell reference '" + reference + "'.");
  *row = static_cast<uint32_t>(r);
  *column = c;
}

/// Returns the non-missing cells in the order of the rows, then of the columns.
std::vector<Cell> read_cells(const std::string &doc, const Workbook &book) {
  std::vector<Cell> cells;
  uint32_t row = 0, column = 0;
  XmlReader xml(doc);
  for (Event e = xml.next(); e != Event::Eof; e = xml.next()) {
    if (e != Event::Start)
      continue;
    if (xml.name() == "row") {
      const auto r = xml.attribute("r");
      const int64_t value = r ? to_integer(*r, "row") : int64_t{row} + 1;
      if (value < 1 || value > kMaxRows)
        fail("invalid row " + std::to_string(value) + ".");
      row = static_cast<uint32_t>(value);
      column = 0;
      continue;
    }
    if (xml.name() != "c")
      continue;
    if (const auto r = xml.attribute("r"))
      parse_reference(*r, &row, &column);
    else if (row == 0 || ++column > kMaxColumns)
      fail("a cell is outside of the sheet.");
    const std::string type = xml.attribute("t").value_or("n");
    NumberKind kind = NumberKind::Number;
    if (const auto s = xml.attribute("s")) {
      const int64_t style = to_integer(*s, "cell style");
      if (style >= 0 && static_cast<size_t>(style) < book.styles.size())
        kind = book.styles[static_cast<size_t>(style)];
    }
    std::string text;
    bool in_value = false;
    for (e = xml.next(); e != Event::Eof; e = xml.next()) {
      if (e == Event::Text) {
        if (in_value)
          text += xml.text();
      } else if (xml.name() == "c") {
        break;
      } else if (xml.name() == "v") {
        in_value = e == Event::Start;
      } else if (e == Event::Start && xml.name() == "is") {
        text = read_rich_text(xml, "is");
      }
    }
    const std::string where =
        "at row " + std::to_string(row) + ", column " + std::to_string(column);
    Value value = convert_cell(type, std::move(text), kind, book, where);
    if (!is_null(value))
      cells.push_back({row, column, std::move(value)});
  }
  const auto before = [](const Cell &a, const Cell &b) {
    return std::pair(a.row, a.column) < std::pair(b.row, b.column);
  };
  if (!std::is_sorted(cells.begin(), cells.end(), before))
    std::stable_sort(cells.begin(), cells.end(), before);
  for (size_t i = 1; i < cells.size(); ++i) {
    if (!before(cells[i - 1], cells[i]))
      fail("a cell is defined twice.");
  }
  return cells;
}

Table to_table(std::vector<Cell> cells) {
  // Columns with a name or a value, by position in the sheet.
  std::map<uint32_t, std::string> names;
  const uint32_t header = cells.empty() ? 0 : cells.front().row;
  for (const auto &cell : cells) {
    auto &name = names[cell.column];
    if (cell.row == header)
      name = value_to_string(cell.value);
  }
  std::vector<size_t> positions(kMaxColumns + 1, 0);
  std::vector<detail::ColumnBuilder> builders(names.size());
  size_t n = 0;
  for (const auto &item : names)
    positions[item.first] = n++;
  size_t n_rows = 0;
  uint32_t row = header;
  for (auto &cell : cells) {
    if (cell.row == header)
      continue;
    if (cell.row != row) {
      row = cell.row;
      ++n_rows;
    }
    auto &builder = builders[positions[cell.column]];
    while (builder.size() + 1 < n_rows)
      builder.add({});
    builder.add(std::move(cell.value));
  }
  Table table;
  detail::ColumnNames unique;
  n = 0;
  for (const auto &item : names) {
    while (builders[n].size() < n_rows)
      builders[n].add({});
    table.add_column(unique.add(item.second, n), builders[n].finish());
    ++n;
  }
  return table;
}

/// Worksheets and settings of a workbook.
struct Book {
  std::map<std::string, Relationship> relationships;
  /// Name and part of every worksheet, in order.
  std::vector<std::pair<std::string, std::string>> sheets;
  bool date1904 = false;
};

Book read_book(Archive &archive) {
  std::string book_path = "xl/workbook.xml";
  for (const auto &item : read_relationships(archive, "")) {
    if (item.second.type == "officeDocument")
      book_path = item.second.target;
  }
  if (book_path.ends_with(".bin"))
    fail("binary workbooks (.xlsb) are not supported.");
  const auto book_doc = archive.read(book_path);
  if (!book_doc)
    fail("the archive does not contain a workbook.");
  Book res;
  res.relationships = read_relationships(archive, book_path);
  XmlReader xml(*book_doc);
  for (Event e = xml.next(); e != Event::Eof; e = xml.next()) {
    if (e != Event::Start)
      continue;
    if (xml.name() == "workbookPr") {
      const std::string value = xml.attribute("date1904").value_or("0");
      res.date1904 = value == "1" || value == "true";
    } else if (xml.name() == "sheet") {
      const auto it = res.relationships.find(xml.attribute("id").value_or(""));
      // Sheets may also be charts.
      if (it == res.relationships.end() || it->second.type != "worksheet")
        continue;
      res.sheets.emplace_back(xml.attribute("name").value_or(""), it->second.target);
    }
  }
  return res;
}

} // namespace

std::vector<std::string> excel_sheets_bytes(std::string_view content) {
  Archive archive(content);
  std::vector<std::string> names;
  for (auto &item : read_book(archive).sheets)
    names.push_back(std::move(item.first));
  return names;
}

Table read_excel_bytes(std::string_view content, const std::string &sheet) {
  Archive archive(content);
  const Book parts = read_book(archive);
  const auto &relationships = parts.relationships;
  Workbook book;
  book.date1904 = parts.date1904;
  const auto found = std::find_if(parts.sheets.begin(), parts.sheets.end(), [&](const auto &item) {
    return sheet.empty() || sheet == item.first;
  });
  if (found == parts.sheets.end()) {
    std::string sheet_names;
    for (const auto &item : parts.sheets)
      sheet_names += (sheet_names.empty() ? "'" : ", '") + item.first + "'";
    fail(sheet_names.empty() ? "the workbook has no sheet."
                             : "there is no sheet '" + sheet + "' among " + sheet_names + ".");
  }
  const std::string &sheet_path = found->second;
  for (const auto &item : relationships) {
    const auto &[type, target] = item.second;
    if (type != "sharedStrings" && type != "styles")
      continue;
    const auto doc = archive.read(target);
    if (doc && type == "styles")
      book.styles = read_styles(*doc);
    else if (doc)
      book.strings = read_shared_strings(*doc);
  }
  const auto doc = archive.read(sheet_path);
  if (!doc)
    fail("the archive does not contain '" + sheet_path + "'.");
  return to_table(read_cells(*doc, book));
}

} // namespace data_cube

#else

namespace data_cube {

Table read_excel_bytes(std::string_view, const std::string &) {
  throw std::invalid_argument("data-cube was built without the Excel reader, "
                              "see option DATA_CUBE_WITH_EXCEL.");
}

std::vector<std::string> excel_sheets_bytes(std::string_view) {
  throw std::invalid_argument("data-cube was built without the Excel reader, "
                              "see option DATA_CUBE_WITH_EXCEL.");
}

} // namespace data_cube

#endif

namespace data_cube {

Table read_excel(const std::string &path, const std::string &sheet) {
  return read_excel_bytes(detail::read_file(path), sheet);
}

std::vector<std::string> excel_sheets(const std::string &path) {
  return excel_sheets_bytes(detail::read_file(path));
}

} // namespace data_cube
