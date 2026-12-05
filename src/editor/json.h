#ifndef FREEJ_EDITOR_JSON_H
#define FREEJ_EDITOR_JSON_H

#include <cstdint>
#include <exception>
#include <map>
#include <string>
#include <variant>
#include <vector>

namespace freej_edit {

// Small, strict JSON value used by the local project contract. No script evaluation.
struct Json {
  using Array = std::vector<Json>;
  using Object = std::map<std::string, Json>;
  using Value = std::variant<std::nullptr_t, bool, std::int64_t, double, std::string, Array, Object>;
  Value value = nullptr;
  Json() = default;
  Json(std::nullptr_t) {}
  Json(bool v) : value(v) {}
  Json(int v) : value(std::int64_t(v)) {}
  Json(std::int64_t v) : value(v) {}
  Json(double v) : value(v) {}
  Json(const char *v) : value(std::string(v ? v : "unknown")) {}
  Json(std::string v) : value(std::move(v)) {}
  Json(Array v) : value(std::move(v)) {}
  Json(Object v) : value(std::move(v)) {}
  bool null() const { return std::holds_alternative<std::nullptr_t>(value); }
  const Json &at(const std::string &key) const;
  bool has(const std::string &key) const;
  std::string dump() const;
  static Json parse(const std::string &text);
};

struct Error : std::exception {
  std::string code, field, message;
  Error(std::string code, std::string field, std::string message);
  const char *what() const noexcept override { return message.c_str(); }
};

}
#endif
