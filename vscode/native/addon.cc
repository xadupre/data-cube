/**
 * @file addon.cc
 * @brief Node-API module reducing viewer snapshots with the data-cube C++ core.
 */
#include <napi.h>

#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include "cube_core/frame.h"
#include "cube_core/table.h"
#include "cube_core/value.h"

namespace {

using data_cube::ColumnBlock;
using data_cube::Table;
using CellValue = data_cube::Value;

/// Dimensions only matter through equality, so every cell becomes a typed text key.
std::string DimensionKey(const Napi::Value &cell) {
  if (cell.IsString())
    return "s" + cell.As<Napi::String>().Utf8Value();
  if (cell.IsNumber())
    return "n" + data_cube::format_double(cell.As<Napi::Number>().DoubleValue());
  if (cell.IsBoolean())
    return cell.As<Napi::Boolean>().Value() ? "b1" : "b0";
  const auto pair = cell.As<Napi::Array>();
  return pair.Get(0u).As<Napi::String>().Utf8Value() + ":" +
         pair.Get(1u).As<Napi::String>().Utf8Value();
}

CellValue MeasureValue(const Napi::Value &cell) {
  if (cell.IsNull() || cell.IsUndefined())
    return std::monostate{};
  if (cell.IsNumber())
    return cell.As<Napi::Number>().DoubleValue();
  if (cell.IsBoolean())
    return cell.As<Napi::Boolean>().Value() ? 1.0 : 0.0;
  if (cell.IsString())
    return cell.As<Napi::String>().Utf8Value();
  const auto pair = cell.As<Napi::Array>();
  const std::string tag = pair.Get(0u).As<Napi::String>().Utf8Value();
  const std::string text = pair.Get(1u).As<Napi::String>().Utf8Value();
  if (tag == "infinity")
    return text.starts_with("-") ? -HUGE_VAL : HUGE_VAL;
  if (tag == "integer")
    return std::stod(text);
  int64_t ns = 0;
  if (tag == "temporal" && data_cube::parse_timestamp(text, &ns))
    return data_cube::Timestamp(ns);
  return text;
}

bool IsCell(const Napi::Value &cell) {
  if (cell.IsNull() || cell.IsNumber() || cell.IsBoolean() || cell.IsString())
    return true;
  if (!cell.IsArray())
    return false;
  const auto pair = cell.As<Napi::Array>();
  return pair.Length() == 2 && pair.Get(0u).IsString() && pair.Get(1u).IsString();
}

bool IsMinMax(const std::string &operation) { return operation == "min" || operation == "max"; }

/// A reduced measure, either source rows (only min/max so far) or computed numbers.
struct Reduced {
  std::vector<size_t> rows;
  std::vector<double> numbers;
  bool computed = false;
};

/// Result of a reduction: the source row giving the coordinates of every group, then
/// one reduced measure per shown measure.
struct Reduction {
  std::vector<size_t> groups;
  std::vector<Reduced> values;
};

class Snapshot {
public:
  Snapshot(Table dimensions, std::vector<ColumnBlock> measures)
      : dimensions_(std::move(dimensions)), measures_(std::move(measures)) {}

  size_t num_dimensions() const { return dimensions_.num_columns(); }
  size_t num_measures() const { return measures_.size(); }

  /// Reduces the dimensions in order, like the JavaScript viewer.
  Reduction reduce(const std::vector<size_t> &shown,
                   const std::vector<std::pair<size_t, std::string>> &steps) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const size_t n = dimensions_.num_rows();
    Reduction result;
    result.groups.resize(n);
    for (size_t i = 0; i < n; ++i)
      result.groups[i] = i;
    for (size_t m : shown) {
      (void)m;
      result.values.push_back({result.groups, {}, false});
    }
    std::vector<std::string> keys = dimensions_.names();
    for (const auto &[dimension, operation] : steps) {
      std::erase(keys, dimensions_.names()[dimension]);
      std::vector<size_t> codes;
      dimensions_.group_by(keys, &codes);
      // Groups of the previous step merge into the groups of the remaining dimensions.
      std::unordered_map<size_t, size_t> positions;
      std::vector<std::vector<size_t>> members;
      std::vector<size_t> groups;
      for (size_t g = 0; g < result.groups.size(); ++g) {
        const size_t source = result.groups[g];
        auto [it, inserted] = positions.try_emplace(codes[source], members.size());
        if (inserted) {
          members.emplace_back();
          groups.push_back(source);
        }
        members[it->second].push_back(g);
      }
      for (size_t k = 0; k < shown.size(); ++k)
        result.values[k] =
            reduce_measure(measures_[shown[k]], result.values[k], members, operation);
      result.groups = std::move(groups);
    }
    return result;
  }

private:
  static Reduced reduce_measure(const ColumnBlock &column, const Reduced &current,
                                const std::vector<std::vector<size_t>> &members,
                                const std::string &operation) {
    Reduced next;
    if (!current.computed && IsMinMax(operation)) {
      // Keeps the selected source row so that the value is displayed exactly as exported.
      const int sign = operation == "min" ? 1 : -1;
      for (const auto &group : members) {
        size_t best = current.rows[group.front()];
        for (size_t g : group) {
          const size_t row = current.rows[g];
          if (column.is_null(best) ||
              (!column.is_null(row) && sign * column.compare(row, best) < 0))
            best = row;
        }
        next.rows.push_back(best);
      }
      return next;
    }
    ColumnBlock values;
    if (current.computed) {
      values = ColumnBlock::from_doubles(current.numbers);
    } else {
      if (!column.is_numeric())
        throw std::invalid_argument("Only minimum and maximum can reduce non-numeric values.");
      values = column.take(current.rows);
    }
    const ColumnBlock reduced = data_cube::aggregate_groups(values, members, operation);
    const ColumnBlock counts = data_cube::aggregate_groups(values, members, "count");
    next.computed = true;
    next.numbers.reserve(members.size());
    for (size_t g = 0; g < members.size(); ++g) {
      // A group without any value stays missing, the core sums it to zero.
      next.numbers.push_back(counts.as_double(g) > 0 ? reduced.as_double(g) : std::nan(""));
    }
    return next;
  }

  Table dimensions_;
  std::vector<ColumnBlock> measures_;
  mutable std::mutex mutex_;
};

Napi::Value NumberCell(Napi::Env env, double value) {
  if (std::isnan(value))
    return env.Null();
  if (std::isinf(value)) {
    auto pair = Napi::Array::New(env, 2);
    pair.Set(0u, "infinity");
    pair.Set(1u, value > 0 ? "inf" : "-inf");
    return pair;
  }
  return Napi::Number::New(env, value);
}

class ReduceWorker : public Napi::AsyncWorker {
public:
  ReduceWorker(Napi::Env env, std::shared_ptr<const Snapshot> snapshot, std::vector<size_t> shown,
               std::vector<std::pair<size_t, std::string>> steps)
      : Napi::AsyncWorker(env), deferred_(Napi::Promise::Deferred::New(env)),
        snapshot_(std::move(snapshot)), shown_(std::move(shown)), steps_(std::move(steps)) {}

  Napi::Promise Promise() const { return deferred_.Promise(); }

  void Execute() override {
    try {
      result_ = snapshot_->reduce(shown_, steps_);
    } catch (const std::exception &error) {
      SetError(error.what());
    }
  }

  void OnOK() override {
    Napi::Env env = Env();
    auto object = Napi::Object::New(env);
    auto groups = Napi::Array::New(env, result_.groups.size());
    for (size_t g = 0; g < result_.groups.size(); ++g)
      groups.Set(g, Napi::Number::New(env, static_cast<double>(result_.groups[g])));
    object.Set("groups", groups);
    auto values = Napi::Array::New(env, result_.values.size());
    for (size_t k = 0; k < result_.values.size(); ++k) {
      const Reduced &reduced = result_.values[k];
      auto item = Napi::Object::New(env);
      if (reduced.computed) {
        auto cells = Napi::Array::New(env, reduced.numbers.size());
        for (size_t g = 0; g < reduced.numbers.size(); ++g)
          cells.Set(g, NumberCell(env, reduced.numbers[g]));
        item.Set("cells", cells);
      } else {
        auto rows = Napi::Array::New(env, reduced.rows.size());
        for (size_t g = 0; g < reduced.rows.size(); ++g)
          rows.Set(g, Napi::Number::New(env, static_cast<double>(reduced.rows[g])));
        item.Set("rows", rows);
      }
      values.Set(k, item);
    }
    object.Set("values", values);
    deferred_.Resolve(object);
  }

  void OnError(const Napi::Error &error) override { deferred_.Reject(error.Value()); }

private:
  Napi::Promise::Deferred deferred_;
  std::shared_ptr<const Snapshot> snapshot_;
  std::vector<size_t> shown_;
  std::vector<std::pair<size_t, std::string>> steps_;
  Reduction result_;
};

class Cube : public Napi::ObjectWrap<Cube> {
public:
  static Napi::Function Define(Napi::Env env) {
    return DefineClass(env, "Cube", {InstanceMethod("reduce", &Cube::Reduce)});
  }

  /// new Cube(rows, dimensions, measures): rows contain the dimensions, then the measures.
  explicit Cube(const Napi::CallbackInfo &info) : Napi::ObjectWrap<Cube>(info) {
    Napi::Env env = info.Env();
    if (info.Length() != 3 || !info[0].IsArray() || !info[1].IsNumber() || !info[2].IsNumber())
      throw Napi::TypeError::New(env, "Expected (rows, dimensions, measures).");
    const auto rows = info[0].As<Napi::Array>();
    const size_t n_dims = info[1].As<Napi::Number>().Uint32Value();
    const size_t n_measures = info[2].As<Napi::Number>().Uint32Value();
    const size_t n = rows.Length();
    std::vector<std::vector<std::string>> keys(n_dims, std::vector<std::string>(n));
    std::vector<std::vector<uint8_t>> valid(n_dims, std::vector<uint8_t>(n, 1));
    std::vector<std::vector<CellValue>> values(n_measures, std::vector<CellValue>(n));
    for (size_t r = 0; r < n; ++r) {
      const Napi::Value item = rows.Get(r);
      if (!item.IsArray() || item.As<Napi::Array>().Length() != n_dims + n_measures)
        throw Napi::TypeError::New(env, "Every row must contain every dimension and measure.");
      const auto row = item.As<Napi::Array>();
      for (size_t c = 0; c < n_dims + n_measures; ++c) {
        const Napi::Value cell = row.Get(c);
        if (!IsCell(cell))
          throw Napi::TypeError::New(env, "Invalid cell in the cube snapshot.");
        if (c >= n_dims)
          values[c - n_dims][r] = MeasureValue(cell);
        else if (cell.IsNull())
          valid[c][r] = 0;
        else
          keys[c][r] = DimensionKey(cell);
      }
    }
    Table table;
    for (size_t d = 0; d < n_dims; ++d)
      table.add_column("d" + std::to_string(d),
                       ColumnBlock::from_strings(std::move(keys[d]), std::move(valid[d])));
    std::vector<ColumnBlock> measures;
    for (auto &column : values)
      measures.push_back(ColumnBlock::from_values(column));
    snapshot_ = std::make_shared<const Snapshot>(std::move(table), std::move(measures));
  }

private:
  /// reduce(shown, steps) returns a promise of {groups, values}, see ReduceWorker::OnOK.
  Napi::Value Reduce(const Napi::CallbackInfo &info) {
    Napi::Env env = info.Env();
    if (info.Length() != 2 || !info[0].IsArray() || !info[1].IsArray())
      throw Napi::TypeError::New(env, "Expected (shown, steps).");
    std::vector<size_t> shown;
    const auto shown_array = info[0].As<Napi::Array>();
    for (uint32_t i = 0; i < shown_array.Length(); ++i) {
      const Napi::Value item = shown_array.Get(i);
      if (!item.IsNumber() || item.As<Napi::Number>().Uint32Value() >= snapshot_->num_measures())
        throw Napi::RangeError::New(env, "Invalid measure index.");
      shown.push_back(item.As<Napi::Number>().Uint32Value());
    }
    std::vector<std::pair<size_t, std::string>> steps;
    const auto steps_array = info[1].As<Napi::Array>();
    for (uint32_t i = 0; i < steps_array.Length(); ++i) {
      const Napi::Value item = steps_array.Get(i);
      if (!item.IsArray() || item.As<Napi::Array>().Length() != 2)
        throw Napi::TypeError::New(env, "Every step must be [dimension, operation].");
      const auto step = item.As<Napi::Array>();
      const Napi::Value dimension = step.Get(0u);
      const Napi::Value operation = step.Get(1u);
      if (!dimension.IsNumber() ||
          dimension.As<Napi::Number>().Uint32Value() >= snapshot_->num_dimensions() ||
          !operation.IsString())
        throw Napi::RangeError::New(env, "Invalid reduction step.");
      const std::string name = operation.As<Napi::String>().Utf8Value();
      if (name != "sum" && name != "min" && name != "max" && name != "mean" && name != "median")
        throw Napi::RangeError::New(env, "Unsupported reduction: " + name);
      steps.emplace_back(dimension.As<Napi::Number>().Uint32Value(), name);
    }
    auto *worker = new ReduceWorker(env, snapshot_, std::move(shown), std::move(steps));
    const Napi::Promise promise = worker->Promise();
    worker->Queue();
    return promise;
  }

  std::shared_ptr<const Snapshot> snapshot_;
};

Napi::Object Initialize(Napi::Env env, Napi::Object exports) {
  exports.Set("Cube", Cube::Define(env));
  return exports;
}

} // namespace

NODE_API_MODULE(data_cube_viewer, Initialize)
