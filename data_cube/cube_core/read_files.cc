/**
 * @file read_files.cc
 * @brief Reads many files of different formats, from directories, glob patterns and
 * zip archives (miniz), into tables.
 */
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "cube_core/detail/reader_helpers.h"
#include "cube_core/readers.h"

#ifdef DATA_CUBE_WITH_ZIP
#include "miniz.h"
#endif

namespace data_cube {

namespace {

namespace fs = std::filesystem;

fs::path to_path(const std::string &utf8) {
  return fs::path(std::u8string(utf8.begin(), utf8.end()));
}

std::string to_utf8(const fs::path &path) {
  const std::u8string text = path.u8string();
  return std::string(text.begin(), text.end());
}

std::string generic_utf8(const fs::path &path) {
  const std::u8string text = path.generic_u8string();
  return std::string(text.begin(), text.end());
}

std::string lower_extension(std::string_view name) {
  const size_t dot = name.find_last_of("./\\");
  if (dot == std::string_view::npos || name[dot] != '.')
    return "";
  std::string ext(name.substr(dot));
  std::transform(ext.begin(), ext.end(), ext.begin(),
                 [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
  return ext;
}

bool is_zip(std::string_view name) { return lower_extension(name) == ".zip"; }

bool is_excel(std::string_view name) {
  const std::string ext = lower_extension(name);
  return ext == ".xlsx" || ext == ".xlsm";
}

bool is_sqlite(std::string_view name) {
  const std::string ext = lower_extension(name);
  return ext == ".db" || ext == ".sqlite" || ext == ".sqlite3";
}

bool is_known(std::string_view name) {
  const std::string ext = lower_extension(name);
  return ext == ".csv" || ext == ".xlsx" || ext == ".xlsm" || ext == ".parquet" || ext == ".db" ||
         ext == ".sqlite" || ext == ".sqlite3";
}

std::string_view base_name(std::string_view name) {
  const size_t slash = name.find_last_of("/\\");
  return slash == std::string_view::npos ? name : name.substr(slash + 1);
}

bool has_wildcard(std::string_view text) {
  return text.find_first_of("*?[") != std::string_view::npos;
}

/// Decodes UTF-8, an invalid byte becomes a code point of its own (0xDC00 + byte)
/// so that any byte sequence can be matched.
std::u32string decode_utf8(std::string_view text) {
  std::u32string res;
  res.reserve(text.size());
  size_t i = 0;
  while (i < text.size()) {
    const auto c = static_cast<unsigned char>(text[i]);
    size_t n = 0;
    char32_t cp = 0;
    if (c < 0x80) {
      n = 1;
      cp = c;
    } else if ((c & 0xE0) == 0xC0 && c >= 0xC2) {
      n = 2;
      cp = c & 0x1F;
    } else if ((c & 0xF0) == 0xE0) {
      n = 3;
      cp = c & 0x0F;
    } else if ((c & 0xF8) == 0xF0 && c <= 0xF4) {
      n = 4;
      cp = c & 0x07;
    }
    bool valid = n > 0 && i + n <= text.size();
    for (size_t k = 1; valid && k < n; ++k) {
      const auto d = static_cast<unsigned char>(text[i + k]);
      valid = (d & 0xC0) == 0x80;
      cp = (cp << 6) | (d & 0x3F);
    }
    // Overlong encodings, surrogates and values above U+10FFFF are invalid.
    if (valid && ((n == 3 && cp < 0x800) || (n == 4 && (cp < 0x10000 || cp > 0x10FFFF)) ||
                  (cp >= 0xD800 && cp <= 0xDFFF)))
      valid = false;
    if (!valid) {
      res.push_back(0xDC00 + c);
      ++i;
      continue;
    }
    res.push_back(cp);
    i += n;
  }
  return res;
}

/// Matches the set ``[...]`` starting at *p* (after ``[``), returns the position after ``]``
/// or npos if the set is not closed.
size_t match_set(std::u32string_view pattern, size_t p, char32_t c, bool *matched) {
  const bool negate = p < pattern.size() && (pattern[p] == U'!' || pattern[p] == U'^');
  if (negate)
    ++p;
  bool found = false;
  bool first = true;
  while (p < pattern.size() && (first || pattern[p] != U']')) {
    first = false;
    char32_t low = pattern[p];
    char32_t high = low;
    if (p + 2 < pattern.size() && pattern[p + 1] == U'-' && pattern[p + 2] != U']') {
      high = pattern[p + 2];
      p += 2;
    }
    if (low <= c && c <= high)
      found = true;
    ++p;
  }
  if (p >= pattern.size())
    return std::u32string_view::npos;
  *matched = found != negate;
  return p + 1;
}

bool match_code_points(std::u32string_view pattern, std::u32string_view text) {
  constexpr size_t npos = std::u32string_view::npos;
  size_t p = 0, t = 0;
  size_t star = npos, star_text = 0;
  while (t < text.size()) {
    if (p < pattern.size() && pattern[p] == U'*') {
      while (p < pattern.size() && pattern[p] == U'*')
        ++p;
      star = p;
      star_text = t;
      continue;
    }
    if (p < pattern.size()) {
      if (pattern[p] == U'?') {
        ++p;
        ++t;
        continue;
      }
      if (pattern[p] == U'[') {
        bool matched = false;
        const size_t next = match_set(pattern, p + 1, text[t], &matched);
        if (next != npos) {
          if (matched) {
            p = next;
            ++t;
            continue;
          }
        } else if (text[t] == U'[') {
          ++p;
          ++t;
          continue;
        }
      } else if (pattern[p] == text[t]) {
        ++p;
        ++t;
        continue;
      }
    }
    if (star == npos)
      return false;
    p = star;
    t = ++star_text;
  }
  while (p < pattern.size() && pattern[p] == U'*')
    ++p;
  return p == pattern.size();
}

/// Matches a UTF-8 name like fnmatch: ``*`` matches any sequence (``/`` included),
/// ``?`` any character, ``[...]`` a character of a set.
bool match(std::string_view pattern, std::string_view text) {
  return match_code_points(decode_utf8(pattern), decode_utf8(text));
}

bool match_any(const std::vector<std::string> &patterns, std::string_view name) {
  return std::any_of(patterns.begin(), patterns.end(), [&](const std::string &pattern) {
    return match(pattern, name) || match(pattern, base_name(name));
  });
}

/// Tells if a file found in a directory or an archive is read.
bool accept(const ReadOptions &options, std::string_view name) {
  if (match_any(options.exclude, name))
    return false;
  if (is_zip(name))
    return true;
  return options.include.empty() ? is_known(name) : match_any(options.include, name);
}

void notify(const ReadOptions &options, const ReadProgress &progress) {
  if (options.progress && !options.progress(progress))
    throw ReadCancelled();
}

// ------------------------------------------------------------------ zip archives

#ifdef DATA_CUBE_WITH_ZIP

[[noreturn]] void fail_zip(const std::string &name, const std::string &message) {
  throw std::invalid_argument("Unable to read the zip archive '" + name + "': " + message);
}

/// A zip archive stored in memory or read from a file on demand.
class ZipArchive {
public:
  ZipArchive(std::string content, std::string name)
      : content_(std::move(content)), name_(std::move(name)) {
    if (!mz_zip_reader_init_mem(&zip_, content_.data(), content_.size(), 0))
      fail_zip(name_, "this is not a zip archive.");
  }

  explicit ZipArchive(const std::string &path) : name_(path) {
    const fs::path name = to_path(path);
    std::error_code error;
    file_.open(name, std::ios::binary);
    const auto size = fs::file_size(name, error);
    if (!file_ || error)
      throw std::invalid_argument("Unable to open file '" + path + "'.");
    zip_.m_pRead = &ZipArchive::read_file;
    zip_.m_pIO_opaque = this;
    if (!mz_zip_reader_init(&zip_, size, 0))
      fail_zip(name_, "this is not a zip archive.");
  }

  ~ZipArchive() { mz_zip_reader_end(&zip_); }
  ZipArchive(const ZipArchive &) = delete;
  ZipArchive &operator=(const ZipArchive &) = delete;

  /// Name and uncompressed size of the files of the archive, directories excluded.
  std::vector<std::pair<std::string, uint64_t>> files() {
    std::vector<std::pair<std::string, uint64_t>> res;
    const mz_uint n = mz_zip_reader_get_num_files(&zip_);
    for (mz_uint i = 0; i < n; ++i) {
      mz_zip_archive_file_stat stat;
      if (!mz_zip_reader_file_stat(&zip_, i, &stat))
        fail_zip(name_, "entry " + std::to_string(i) + " is invalid.");
      if (stat.m_is_directory)
        continue;
      // stat.m_filename is truncated to 512 bytes.
      std::string entry(mz_zip_reader_get_filename(&zip_, i, nullptr, 0), '\0');
      entry.resize(
          mz_zip_reader_get_filename(&zip_, i, entry.data(), static_cast<mz_uint>(entry.size())) -
          1);
      const std::string_view base = base_name(entry);
      // Metadata added by macOS.
      if (entry.starts_with("__MACOSX/") || base.starts_with("._"))
        continue;
      res.emplace_back(entry, static_cast<uint64_t>(stat.m_uncomp_size));
    }
    return res;
  }

  /// Returns the content of an entry.
  std::string extract(const std::string &entry) {
    mz_uint32 index = 0;
    mz_zip_archive_file_stat stat;
    if (!mz_zip_reader_locate_file_v2(&zip_, entry.c_str(), nullptr, MZ_ZIP_FLAG_CASE_SENSITIVE,
                                      &index))
      fail_zip(name_, "there is no entry '" + entry + "'.");
    if (!mz_zip_reader_file_stat(&zip_, index, &stat))
      fail_zip(name_, "the entry '" + entry + "' is invalid.");
    if (stat.m_is_encrypted)
      fail_zip(name_, "the entry '" + entry + "' is encrypted.");
    // Deflate never expands more than 1032 times: checked before the allocation.
    if (stat.m_uncomp_size / 1032 > stat.m_comp_size + 1)
      fail_zip(name_, "the entry '" + entry + "' has an invalid size.");
    std::string res(static_cast<size_t>(stat.m_uncomp_size), '\0');
    if (!mz_zip_reader_extract_to_mem(&zip_, index, res.data(), res.size(), 0))
      fail_zip(name_, "the entry '" + entry + "' cannot be extracted: " +
                          mz_zip_get_error_string(mz_zip_get_last_error(&zip_)) + ".");
    return res;
  }

private:
  static size_t read_file(void *opaque, mz_uint64 offset, void *buffer, size_t n) {
    auto *self = static_cast<ZipArchive *>(opaque);
    self->file_.clear();
    self->file_.seekg(static_cast<std::streamoff>(offset));
    self->file_.read(static_cast<char *>(buffer), static_cast<std::streamsize>(n));
    return static_cast<size_t>(self->file_.gcount());
  }

  std::string content_;
  std::string name_;
  std::ifstream file_;
  mz_zip_archive zip_{};
};

#else

[[noreturn]] void no_zip() {
  throw std::invalid_argument("data-cube was built without the zip reader, "
                              "see option DATA_CUBE_WITH_ZIP.");
}

class ZipArchive {
public:
  ZipArchive(std::string, std::string) { no_zip(); }
  explicit ZipArchive(const std::string &) { no_zip(); }
  std::vector<std::pair<std::string, uint64_t>> files() { no_zip(); }
  std::string extract(const std::string &) { no_zip(); }
};

#endif

// ------------------------------------------------------------------- enumeration

constexpr size_t kMaxZipDepth = 8;
constexpr size_t kMaxZipEntries = 1000000;
constexpr uint64_t kMaxNestedZipBytes = uint64_t{1} << 31;

class Enumerator {
public:
  explicit Enumerator(const ReadOptions &options) : options_(options) {}

  std::vector<FileSource> run(const std::vector<std::string> &paths) {
    for (const auto &path : paths) {
      std::error_code error;
      if (fs::exists(to_path(path), error))
        add_named(path);
      else if (has_wildcard(path))
        expand_glob(path);
      else
        throw std::invalid_argument("Unable to find '" + path + "'.");
    }
    // A file may be found twice, by two patterns for example.
    std::vector<FileSource> res;
    std::unordered_set<std::string> seen;
    for (auto &source : sources_) {
      if (seen.insert(identity(source)).second)
        res.push_back(std::move(source));
    }
    return res;
  }

  /// Canonical path of the file followed by the entries, separated by a character
  /// which cannot appear in a path.
  static std::string identity(const FileSource &source) {
    std::error_code error;
    fs::path path = fs::weakly_canonical(to_path(source.path), error);
    if (error)
      path = fs::absolute(to_path(source.path), error).lexically_normal();
    std::string res = generic_utf8(path);
    for (const auto &entry : source.entries) {
      res += '\0';
      res += entry;
    }
    return res;
  }

private:
  void add(FileSource source) {
    sources_.push_back(std::move(source));
    ReadProgress progress;
    progress.step = ReadStep::Enumerate;
    progress.index = sources_.size();
    progress.path = sources_.back().path;
    progress.entry = sources_.back().entry();
    notify(options_, progress);
  }

  /// Adds a path named by the user or matching a pattern, any extension is accepted.
  void add_named(const std::string &path) {
    std::error_code error;
    if (fs::is_directory(to_path(path), error)) {
      add_directory(path);
      return;
    }
    if (match_any(options_.exclude, path))
      return;
    if (!is_zip(path) && !options_.include.empty() && !match_any(options_.include, path))
      return;
    add_file(path);
  }

  /// Adds a file or the content of an archive without filtering it.
  void add_file(const std::string &path) {
    if (is_zip(path)) {
      ZipArchive archive(path);
      add_archive(archive, path, {});
      return;
    }
    FileSource source;
    source.path = path;
    std::error_code error;
    const auto size = fs::file_size(to_path(path), error);
    source.size = error ? 0 : static_cast<uint64_t>(size);
    add(std::move(source));
  }

  void add_directory(const std::string &path) {
    const fs::path directory = to_path(path);
    std::vector<std::pair<std::string, std::string>> files;
    std::error_code error;
    for (auto it = fs::recursive_directory_iterator(directory, error);
         !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
      const std::string relative = generic_utf8(it->path().lexically_relative(directory));
      std::error_code status;
      if (base_name(relative).starts_with(".")) {
        if (it->is_directory(status))
          it.disable_recursion_pending();
        continue;
      }
      if (it->is_regular_file(status) && accept(options_, relative))
        files.emplace_back(relative, generic_utf8(it->path()));
    }
    if (error)
      throw std::invalid_argument("Unable to list the directory '" + path +
                                  "': " + error.message() + ".");
    std::sort(files.begin(), files.end());
    for (const auto &file : files)
      add_file(file.second);
  }

  void add_archive(ZipArchive &archive, const std::string &path,
                   const std::vector<std::string> &parents) {
    const auto files = archive.files();
    entries_ += files.size();
    if (entries_ > kMaxZipEntries)
      throw std::invalid_argument("Unable to read the zip archive '" + path +
                                  "': it contains more than " + std::to_string(kMaxZipEntries) +
                                  " entries.");
    for (const auto &[entry, size] : files) {
      if (!accept(options_, entry))
        continue;
      std::vector<std::string> entries = parents;
      entries.push_back(entry);
      if (is_zip(entry)) {
        FileSource container{path, entries, size};
        if (entries.size() > kMaxZipDepth)
          throw std::invalid_argument("Unable to read the zip archive '" + container.name() +
                                      "': more than " + std::to_string(kMaxZipDepth) +
                                      " nested archives.");
        nested_bytes_ += size;
        if (nested_bytes_ > kMaxNestedZipBytes)
          throw std::invalid_argument("Unable to read the zip archive '" + container.name() +
                                      "': nested archives exceed " +
                                      std::to_string(kMaxNestedZipBytes) + " bytes.");
        // Gives the callback a chance to cancel even if no file is found.
        ReadProgress progress;
        progress.step = ReadStep::Enumerate;
        progress.index = sources_.size();
        progress.path = path;
        progress.entry = container.entry();
        notify(options_, progress);
        ZipArchive nested(archive.extract(entry), container.name());
        add_archive(nested, path, entries);
        continue;
      }
      add(FileSource{path, std::move(entries), size});
    }
  }

  /// Expands a pattern, ``**`` is any number of directories.
  void expand_glob(const std::string &pattern) {
    const fs::path path = to_path(pattern);
    fs::path root = path.root_path();
    std::vector<std::string> parts;
    for (const auto &part : path.relative_path())
      parts.push_back(to_utf8(part));
    // The beginning of the pattern without wildcards.
    size_t first = 0;
    while (first < parts.size() && !has_wildcard(parts[first])) {
      root /= to_path(parts[first]);
      ++first;
    }
    std::vector<fs::path> found;
    walk(root.empty() ? fs::path(".") : root, root.empty(), parts, first, &found);
    std::sort(found.begin(), found.end());
    found.erase(std::unique(found.begin(), found.end()), found.end());
    for (const auto &file : found)
      add_named(generic_utf8(file));
  }

  void walk(const fs::path &directory, bool relative, const std::vector<std::string> &parts,
            size_t index, std::vector<fs::path> *found) {
    std::error_code error;
    if (index == parts.size()) {
      if (fs::exists(directory, error))
        found->push_back(directory);
      return;
    }
    const std::string &part = parts[index];
    if (part == "**") {
      walk(directory, relative, parts, index + 1, found);
      for (auto it = fs::directory_iterator(directory, error);
           !error && it != fs::directory_iterator(); it.increment(error)) {
        const std::string name = to_utf8(it->path().filename());
        std::error_code status;
        // Symbolic links may create loops, they are not followed like in add_directory.
        if (!name.starts_with(".") && !it->is_symlink(status) && it->is_directory(status))
          walk(child(directory, relative, it->path()), false, parts, index, found);
      }
      return;
    }
    if (!has_wildcard(part)) {
      walk(child(directory, relative, to_path(part)), false, parts, index + 1, found);
      return;
    }
    for (auto it = fs::directory_iterator(directory, error);
         !error && it != fs::directory_iterator(); it.increment(error)) {
      const std::string name = to_utf8(it->path().filename());
      if (name.starts_with(".") && !part.starts_with("."))
        continue;
      if (match(part, name))
        walk(child(directory, relative, it->path().filename()), false, parts, index + 1, found);
    }
  }

  /// Keeps paths relative when the pattern is relative.
  static fs::path child(const fs::path &directory, bool relative, const fs::path &name) {
    return relative ? name.filename() : directory / name.filename();
  }

  const ReadOptions &options_;
  std::vector<FileSource> sources_;
  size_t entries_ = 0;
  uint64_t nested_bytes_ = 0;
};

// ----------------------------------------------------------------------- reading

/// Loads the content of the sources, keeps the archives of the previous one open.
class Loader {
public:
  std::string load(const FileSource &source) {
    if (source.entries.empty())
      return detail::read_file(source.path);
    if (levels_.empty() || path_ != source.path) {
      levels_.clear();
      path_ = source.path;
      levels_.push_back({"", std::make_unique<ZipArchive>(source.path)});
    }
    // levels_[k] is the archive found at source.entries[k - 1].
    size_t k = 1;
    while (k < levels_.size() && k < source.entries.size() &&
           levels_[k].entry == source.entries[k - 1])
      ++k;
    levels_.resize(k);
    for (; k < source.entries.size(); ++k) {
      const std::string &entry = source.entries[k - 1];
      levels_.push_back({entry, std::make_unique<ZipArchive>(levels_.back().archive->extract(entry),
                                                             source.path + "/" + entry)});
    }
    return levels_.back().archive->extract(source.entries.back());
  }

private:
  struct Level {
    std::string entry;
    std::unique_ptr<ZipArchive> archive;
  };
  std::string path_;
  std::vector<Level> levels_;
};

ColumnBlock constant(const std::string &value, size_t n) {
  return value.empty() ? ColumnBlock(ColumnType::String, n) : ColumnBlock::full(n, value);
}

void add_provenance(Table *table, const ReadOptions &options, const FileSource &source,
                    const std::string &sheet) {
  const size_t n = table->num_rows();
  if (!options.source_column.empty())
    table->add_column(options.source_column, constant(source.name(), n));
  if (!options.file_column.empty())
    table->add_column(options.file_column, constant(source.path, n));
  if (!options.entry_column.empty())
    table->add_column(options.entry_column, constant(source.entry(), n));
  if (!options.sheet_column.empty())
    table->add_column(options.sheet_column, constant(sheet, n));
}

Table read_content(std::string_view content, const std::string &name, const ReadOptions &options,
                   const std::string &sheet) {
  if (is_excel(name))
    return read_excel_bytes(content, sheet);
  const std::string ext = lower_extension(name);
  if (is_sqlite(name) || ext == ".parquet")
    return read_table_bytes(content, name);
  return read_csv_string(std::string(content), options.csv);
}

} // namespace

std::string FileSource::entry() const {
  std::string res;
  for (const auto &e : entries)
    res += (res.empty() ? "" : "/") + e;
  return res;
}

std::string FileSource::name() const { return entries.empty() ? path : path + "/" + entry(); }

std::vector<FileSource> enumerate_files(const std::vector<std::string> &paths,
                                        const ReadOptions &options) {
  return Enumerator(options).run(paths);
}

std::vector<Table> read_tables(const std::vector<std::string> &paths, const ReadOptions &options) {
  const std::vector<FileSource> sources = enumerate_files(paths, options);
  if (sources.empty()) {
    std::string names;
    for (const auto &path : paths)
      names += (names.empty() ? "'" : ", '") + path + "'";
    throw std::invalid_argument("No file was found in " + (names.empty() ? "[]" : names) + ".");
  }
  ReadProgress progress;
  progress.step = ReadStep::Read;
  progress.total = sources.size();
  for (const auto &source : sources)
    progress.total_bytes += source.size;

  std::vector<Table> tables;
  Loader loader;
  for (const auto &source : sources) {
    const std::string name = source.name();
    progress.path = source.path;
    progress.entry = source.entry();
    progress.sheet.clear();
    try {
      // A database on disk is opened by SQLite to see the transactions in its WAL file.
      const bool database = source.entries.empty() && is_sqlite(name);
      const std::string content = database ? std::string() : loader.load(source);
      std::vector<std::string> sheets{""};
      if (is_excel(name)) {
        const std::vector<std::string> names = excel_sheets_bytes(content);
        if (options.all_sheets)
          sheets = names;
        else
          sheets[0] = options.sheet.empty() && !names.empty() ? names[0] : options.sheet;
      }
      for (size_t i = 0; i < sheets.size(); ++i) {
        tables.push_back(database ? read_sqlite(source.path)
                                  : read_content(content, name, options, sheets[i]));
        add_provenance(&tables.back(), options, source, sheets[i]);
        progress.sheet = sheets[i];
        if (i + 1 < sheets.size())
          notify(options, progress);
      }
    } catch (const std::invalid_argument &e) {
      throw std::invalid_argument("Unable to read '" + name + "': " + e.what());
    }
    ++progress.index;
    progress.bytes += source.size;
    notify(options, progress);
  }
  return tables;
}

Table concat_tables(const std::vector<Table> &tables, const ProgressCallback &progress) {
  if (!progress)
    return Table::concat(tables);
  std::vector<std::string> names;
  std::unordered_set<std::string> seen;
  std::unordered_map<std::string, ColumnType> types;
  for (const auto &t : tables) {
    for (size_t i = 0; i < t.num_columns(); ++i) {
      const auto &n = t.names()[i];
      if (seen.insert(n).second) {
        names.push_back(n);
        types[n] = t.column(i).type();
      } else {
        types[n] = ColumnBlock::concat_type(types[n], t.column(i).type());
      }
    }
  }
  if (names.empty())
    return Table::concat(tables);
  // Same algorithm as Table::concat, one column at a time.
  Table res;
  ReadProgress p;
  p.step = ReadStep::Concat;
  p.total = names.size();
  for (const auto &n : names) {
    ColumnBlock c(types[n], 0);
    for (const auto &t : tables) {
      if (t.has_column(n)) {
        ColumnBlock part = t.column(n);
        if (part.type() != c.type())
          part = part.cast(c.type());
        c.append(part);
      } else {
        c.append(ColumnBlock(c.type(), t.num_rows()));
      }
    }
    res.add_column(n, std::move(c));
    p.index = res.num_columns();
    if (!progress(p))
      throw ReadCancelled();
  }
  return res;
}

Table read_files(const std::vector<std::string> &paths, const ReadOptions &options) {
  std::vector<Table> tables = read_tables(paths, options);
  if (tables.size() == 1)
    return std::move(tables[0]);
  return concat_tables(tables, options.progress);
}

} // namespace data_cube
