#include "geometry_cue.h"
#include "local_write.h"
#include "media.h"
#include "review_inputs.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <set>

namespace freej_edit {
namespace {
[[noreturn]] void invalid(const std::string &message) {
  throw Error("invalid_geometry_cue", "/cue", message);
}
void object(const Json &v, std::initializer_list<const char *> keys) {
  const auto *obj = std::get_if<Json::Object>(&v.value);
  if (!obj || obj->size() != keys.size()) invalid("expected exact cue fields");
  for (auto key : keys) if (!obj->count(key)) invalid(std::string("missing field: ") + key);
}
const Json::Array &array(const Json &v, std::size_t low, std::size_t high) {
  const auto *a = std::get_if<Json::Array>(&v.value);
  if (!a || a->size() < low || a->size() > high) invalid("array exceeds cue bounds");
  return *a;
}
std::string string(const Json &v) {
  const auto *s = std::get_if<std::string>(&v.value);
  if (!s || s->empty() || s->size() > 128 || s->find('\0') != std::string::npos)
    invalid("expected a bounded nonempty string");
  return *s;
}
double number(const Json &v, double low, double high) {
  double n;
  if (const auto *i = std::get_if<std::int64_t>(&v.value)) n = *i;
  else if (const auto *d = std::get_if<double>(&v.value)) n = *d;
  else invalid("expected a finite number");
  if (!std::isfinite(n) || n < low || n > high) invalid("number exceeds cue bounds");
  return n;
}
std::int64_t integer(const Json &v, std::int64_t low, std::int64_t high) {
  const auto *i = std::get_if<std::int64_t>(&v.value);
  if (!i || *i < low || *i > high) invalid("integer exceeds cue bounds");
  return *i;
}
GeoPath::Point point(const Json &x, const Json &y) {
  return {number(x, -32768, 32767), number(y, -32768, 32767)};
}
GeoPath path_commands(const Json &definition) {
  GeoPath path;
  for (const auto &command : array(definition, 1, 65536)) {
    const auto &c = array(command, 1, 7);
    const auto op = string(c[0]);
    bool ok = true;
    if (op == "M" && c.size() == 3) path.move_to(point(c[1], c[2]));
    else if (op == "L" && c.size() == 3) ok = path.line_to(point(c[1], c[2]));
    else if (op == "C" && c.size() == 7)
      ok = path.cubic_to(point(c[1], c[2]), point(c[3], c[4]), point(c[5], c[6]));
    else if (op == "Z" && c.size() == 1 && path.has_anchor()) ok = path.close();
    else invalid("unsupported path command");
    if (!ok) invalid("invalid path anchor or flattening budget exceeded");
  }
  return path;
}
void canvas_size(GeometryCue &cue, const Json &canvas) {
  object(canvas, {"width", "height"});
  cue.width = integer(canvas.at("width"), 1, 16384);
  cue.height = integer(canvas.at("height"), 1, 16384);
  if (std::int64_t(cue.width) * cue.height > 16777216) invalid("canvas exceeds 16 megapixels");
}
std::string hash(const std::string &bytes) {
  return digest_bytes(reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size());
}
const Json::Array &cue_frames(const GeometryCue &cue) {
  return std::get<Json::Array>(cue.document.at("frames").value);
}
}

GeoDrawing PathReveal::drawing(double progress) const {
  const auto tip = path.sample(progress);
  GeoDrawing result;
  if (!result.append({GeoDrawing::Kind::clear, 0}) ||
      (progress > 0 && !result.stroke_prefix(path, tip, {}, stroke_color)) ||
      !result.append({GeoDrawing::Kind::circle_fill, marker_color,
                      std::int16_t(std::lround(tip.point.x)), std::int16_t(std::lround(tip.point.y)),
                      marker_radius}))
    invalid("path reveal exceeds raster bounds or 65536 marks");
  return result;
}

GeometryCue parse_path_reveal(const Json &definition) {
  const auto bytes = definition.dump();
  if (bytes.size() > GeometryCue::max_bytes) invalid("cue exceeds 4 MiB");
  object(definition, {"canvas", "path", "stroke", "marker"});
  GeometryCue cue;
  canvas_size(cue, definition.at("canvas"));
  const auto &path = definition.at("path");
  const auto &marker = definition.at("marker");
  object(path, {"id", "commands"});
  object(marker, {"radius", "color"});
  PathReveal reveal;
  reveal.name = string(path.at("id"));
  reveal.path = path_commands(path.at("commands"));
  if (reveal.path.segments().empty()) invalid("path reveal requires a drawable path");
  if (reveal.path.segments().size() > GeoDrawing::max_marks - 2)
    invalid("path reveal exceeds 65536 raster marks with its marker");
  reveal.stroke_color = integer(definition.at("stroke"), 0, UINT32_MAX);
  reveal.marker_color = integer(marker.at("color"), 0, UINT32_MAX);
  reveal.marker_radius = integer(marker.at("radius"), 0, 32767);
  cue.reveal = std::move(reveal);
  cue.digest = hash(bytes);
  cue.document = definition;
  return cue;
}

std::size_t GeometryCue::frames() const { return cue_frames(*this).size(); }
std::size_t GeometryCue::layers() const {
  return std::get<Json::Array>(document.at("layers").value).size();
}

GeoDrawing GeometryCue::drawing(std::size_t frame, std::size_t layer) const {
  if (kind != CueKind::geometry || frame >= frames() || layer >= layers())
    invalid("expected a geometry cue and valid frame and layer indices");
  const auto &commands = std::get<Json::Array>(
      std::get<Json::Array>(cue_frames(*this)[frame].at("layers").value)[layer].value);
  GeoDrawing result;
  for (const auto &command : commands) {
    const auto &c = array(command, 2, 6);
    auto op = string(c[0]);
    bool ok = false;
    if (op == "clear") {
      if (c.size() != 2) invalid("clear requires a color");
      ok = result.append({GeoDrawing::Kind::clear, std::uint32_t(integer(c[1], 0, UINT32_MAX))});
    } else if (op == "stroke") {
      if (c.size() != 6) invalid("stroke requires path, end, offset x/y and color");
      auto index = integer(c[1], 0, paths.size() ? paths.size() - 1 : 0);
      if (paths.empty()) invalid("stroke references a missing path");
      ok = result.stroke(paths[index], number(c[2], 0, 1), point(c[3], c[4]),
                         std::uint32_t(integer(c[5], 0, UINT32_MAX)));
    } else if (op == "circle_fill") {
      if (c.size() != 5) invalid("filled tip requires integer x/y, radius and color");
      ok = result.append({GeoDrawing::Kind::circle_fill,
          std::uint32_t(integer(c[4], 0, UINT32_MAX)),
          std::int16_t(integer(c[1], -32768, 32767)),
          std::int16_t(integer(c[2], -32768, 32767)),
          std::int16_t(integer(c[3], 0, 32767))});
    } else invalid("unsupported drawing command");
    if (!ok) invalid("drawing exceeds raster bounds or 65536 marks");
  }
  return result;
}

#ifdef WITH_CAIRO
namespace {

std::vector<VectorCommand> vector_program(const Json::Array &list) {
  std::vector<VectorCommand> commands;
  commands.reserve(list.size());
  for (const auto &command : list) {
    const auto &c = array(command, 1, 7);
    const auto op = string(c[0]);
    const auto specs = vector_ops();
    const auto found = std::find_if(specs.begin(), specs.end(), [&](const auto &spec) { return spec.name == op; });
    const auto count = c.size() - 1;
    if (found == specs.end() || count < found->min_args || count > found->max_args)
      invalid("unknown vector command or wrong argument count: " + op);
    VectorCommand result{found->op};
    result.count = count;
    for (std::size_t i = 0; i < count; ++i) {
      if (result.op == VectorOp::line_dash && i == 0) {
        for (const auto &dash : array(c[i + 1], 0, 32))
          result.dashes.push_back(number(dash, 0, 32767));
      } else if (const auto *name = std::get_if<std::string>(&c[i + 1].value)) {
        const auto style = vector_style_value(result.op, *name);
        if (!style || i != 0) invalid("unknown vector style");
        result.args[i] = *style;
      } else {
        result.args[i] = number(c[i + 1], INT32_MIN, UINT32_MAX);
      }
    }
    commands.push_back(result);
  }
  return commands;
}

} // namespace

bool GeometryCue::paint_vector(std::size_t frame, std::size_t layer, VectorPainter &painter,
                               const std::function<void()> &check) const {
  if (kind != CueKind::vector || frame >= frames() || layer >= layers())
    invalid("expected a vector cue and valid frame and layer indices");
  const auto &program = vector_frames.at(frame * layers() + layer);
  for (std::size_t i = 0; i < program.size(); ++i) {
    if (check && i % 64 == 0) check();
    if (!painter.apply(program[i])) return false;
  }
  return painter.complete();
}
#endif

GeometryCue parse_geometry_cue(const std::string &text) {
  if (text.size() > GeometryCue::max_bytes) invalid("cue exceeds 4 MiB");
  GeometryCue cue;
  cue.document = Json::parse(text);
  const auto &doc = cue.document;
  if (!doc.has("format")) invalid("expected cue format");
  const auto format = string(doc.at("format"));
  if (format == "freej-geometry-cue") {
    object(doc, {"format", "version", "canvas", "alpha", "cadence", "seed", "paths", "layers", "frames"});
  } else if (format == "freej-vector-cue") {
    object(doc, {"format", "version", "canvas", "alpha", "cadence", "seed", "layers", "frames"});
#ifndef WITH_CAIRO
    throw Error("unavailable_capability", "/cue", "vector cues require Cairo");
#endif
    cue.kind = CueKind::vector;
  } else invalid("unknown cue format");
  if (integer(doc.at("version"), 1, INT64_MAX) != 1) invalid("unsupported cue version");
  if (string(doc.at("alpha")) != "straight-rgba8") invalid("expected straight-rgba8 alpha");
  canvas_size(cue, doc.at("canvas"));
  object(doc.at("cadence"), {"num", "den"});
  auto num = integer(doc.at("cadence").at("num"), 1, 240000);
  auto den = integer(doc.at("cadence").at("den"), 1, 100000);
  if (double(num) / den > 240) invalid("cadence exceeds 240 fps");
  integer(doc.at("seed"), 0, UINT32_MAX);
  std::set<std::string> names;
  for (const auto &layer : array(doc.at("layers"), 1, 8))
    if (!names.insert(string(layer)).second) invalid("layer names must be unique");
  std::size_t segments = 0;
  if (cue.kind == CueKind::geometry) for (const auto &definition : array(doc.at("paths"), 0, 256)) {
    auto path = path_commands(definition);
    segments += path.segments().size();
    if (segments > 65536) invalid("cue exceeds 65536 path segments");
    cue.paths.push_back(std::move(path));
  }
  std::size_t commands = 0, marks = 0;
  const auto &frames = array(doc.at("frames"), 1, 4096);
  for (std::size_t f = 0; f < frames.size(); ++f) {
    const auto &frame = frames[f];
    object(frame, {"controls", "layers"});
    const auto *controls = std::get_if<Json::Object>(&frame.at("controls").value);
    if (!controls || controls->size() > 32) invalid("expected up to 32 captured controls");
    for (const auto &[name, value] : *controls) {
      string(Json(name)); number(value, -1e9, 1e9);
    }
    const auto &layers = array(frame.at("layers"), cue.layers(), cue.layers());
    for (std::size_t l = 0; l < layers.size(); ++l) {
      const auto &list = array(layers[l], 1, 65536);
      const auto &first = array(list.front(), cue.kind == CueKind::geometry ? 2 : 1, 2);
      if (string(first[0]) != "clear") invalid("every frame/layer must start with clear");
      commands += list.size();
      if (commands > 65536) invalid("cue exceeds 65536 drawing commands");
#ifdef WITH_CAIRO
      if (cue.kind == CueKind::vector) {
        cue.vector_frames.push_back(vector_program(list));
        std::unique_ptr<cairo_surface_t, decltype(&cairo_surface_destroy)> test(
            cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1), cairo_surface_destroy);
        VectorPainter painter(test.get());
        if (!cue.paint_vector(f, l, painter))
          invalid("invalid vector command, transform, or unbalanced save/restore");
        continue;
      }
#endif
      marks += cue.drawing(f, l).mark_count();
      if (marks > 4194304) invalid("cue exceeds 4194304 raster marks");
    }
  }
  cue.digest = hash(text);
  return cue;
}

GeometryCue load_geometry_cue(const std::filesystem::path &path, const std::string &digest) {
  if (digest.size() != 64 || digest.find_first_not_of("0123456789abcdef") != std::string::npos)
    invalid("expected a lowercase SHA-256 cue identity");
  ReviewInput input(path);
  std::ifstream file(input.opened_path(), std::ios::binary);
  std::string text;
  char c;
  while (file.get(c)) {
    if (text.size() == GeometryCue::max_bytes) invalid("cue exceeds 4 MiB");
    text += c;
  }
  if (!file.eof()) invalid("could not read complete cue");
  input.verify();
  if (hash(text) != digest) invalid("cue SHA-256 does not match the saved identity");
  return parse_geometry_cue(text);
}

std::filesystem::path geometry_cue_path(const std::string &relative) {
  std::filesystem::path path(relative);
  if (relative.empty() || relative.find('\0') != std::string::npos || path.is_absolute() ||
      path.generic_string() != relative) invalid("cue path must be canonical project-relative");
  for (const auto &part : path) if (part == "." || part == ".." || part.empty())
    invalid("cue path must be canonical project-relative");
  auto absolute = std::filesystem::current_path() / path;
  if (std::filesystem::weakly_canonical(absolute) != absolute)
    invalid("cue path may not traverse symlinks");
  return absolute;
}

std::string export_geometry_cue(const std::filesystem::path &path, const std::string &text, CueKind expected) {
  auto cue = parse_geometry_cue(text); // Validate every frame before touching output.
  if (cue.kind != expected) invalid("cue format must match the layer type");
  const auto bytes = cue.document.dump() + "\n";
  if (bytes.size() > GeometryCue::max_bytes) invalid("canonical cue exceeds 4 MiB");
  LocalWriteLock lock(path, "/cue", "/cue", "geometry cue");
  if (std::filesystem::exists(path)) invalid("cue output already exists; choose a new revision path");
  publish_local_file(path, bytes, "/cue", "geometry cue");
  return hash(bytes);
}
}
