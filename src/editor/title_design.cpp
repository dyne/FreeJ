#include "title_design.h"
#include <set>

namespace freej_edit {
namespace {
const Json::Object &object(const Json &v, const std::string &path) {
  auto o = std::get_if<Json::Object>(&v.value);
  if (!o) throw Error("invalid_request", path, "expected object");
  return *o;
}
const Json &lookup(const Json &map, const std::string &key, const std::string &path) {
  if (!map.has(key)) throw Error("invalid_request", path, "unknown name: " + key);
  return map.at(key);
}
void resolve_color(Json &v, const Json &design, const std::string &path) {
  const auto *s = std::get_if<std::string>(&v.value);
  if (s && s->starts_with('$')) {
    if (!design.has("colors")) throw Error("invalid_request", path, "missing color palette");
    v = lookup(design.at("colors"), s->substr(1), path);
  }
}
void check_roles(const Json &roles, const std::string &path, const Json &base, bool overrides) {
  static const std::set<std::string> style_keys{"font","size","wrap_width","align","padding",
    "foreground","background","outline","safe","transform","anchor"};
  for (const auto &[name, role] : object(roles, path)) {
    if (name.empty() || (overrides && !base.has(name)))
      throw Error("invalid_request", path + "/" + name, "expected a declared role");
    for (const auto &[key, ignored] : object(role, path + "/" + name))
      if (!style_keys.contains(key))
        throw Error("invalid_request", path + "/" + name + "/" + key, "unknown style field");
  }
}
}
void validate_design(const Json &design) {
  for (const auto &[key, value] : object(design, "/design")) {
    if (key == "colors") {
      for (const auto &[name, token] : object(value, "/design/colors")) {
        const auto *s = std::get_if<std::string>(&token.value);
        if (name.empty() || !s || s->size() != 9 || s->front() != '#' ||
            s->find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos)
          throw Error("invalid_request", "/design/colors/" + name, "expected named #RRGGBBAA color");
      }
    } else if (key == "roles") {
      check_roles(value, "/design/roles", value, false);
    } else if (key == "formats") {
      if (!design.has("roles")) throw Error("invalid_request", "/design/roles", "format overrides require roles");
      for (const auto &[format, overrides] : object(value, "/design/formats")) {
        if (format != "portrait" && format != "landscape" && format != "square")
          throw Error("invalid_request", "/design/formats/" + format, "unknown canvas format");
        check_roles(overrides, "/design/formats/" + format, design.at("roles"), true);
      }
    } else throw Error("invalid_request", "/design/" + key, "unknown design field");
  }
}
Json resolve_title(const Json &design, const Json &cue, const std::string &format,
                   const std::string &field) {
  Json::Object values;
  if (cue.has("role")) {
    auto role = std::get_if<std::string>(&cue.at("role").value);
    if (!role || role->empty() || !design.has("roles"))
      throw Error("invalid_request", field + "/role", "expected a named design role");
    values = object(lookup(design.at("roles"), *role, field + "/role"), field + "/role");
    if (design.has("formats") && design.at("formats").has(format)) {
      const auto &overrides = design.at("formats").at(format);
      if (overrides.has(*role))
        for (const auto &[k,v] : object(overrides.at(*role), field + "/role")) values[k] = v;
    }
  }
  for (const auto &[k,v] : object(cue, field)) if (k != "role") values[k] = v;
  for (auto k : {"foreground","background"})
    if (values.contains(k)) resolve_color(values.at(k), design, field + "/" + k);
  if (values.contains("outline") && values.at("outline").has("color"))
    resolve_color(std::get<Json::Object>(values.at("outline").value).at("color"), design, field + "/outline/color");
  if (values.contains("anchor")) {
    static const std::set<std::string> anchors{"top-left","top-center","top-right","center-left",
      "center","center-right","bottom-left","bottom-center","bottom-right"};
    const auto *anchor = std::get_if<std::string>(&values.at("anchor").value);
    if (!anchor || !anchors.contains(*anchor))
      throw Error("invalid_request", field + "/anchor", "unknown safe-area anchor");
  }
  return values;
}
}
