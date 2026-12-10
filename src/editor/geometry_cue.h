#pragma once

#include "json.h"
#include "../vector_painter.h"
#include <geo_layer.h>
#include <filesystem>
#include <functional>
#include <optional>

namespace freej_edit {

enum class CueKind { geometry, vector };

struct PathReveal {
  std::string name;
  GeoPath path;
  std::uint32_t stroke_color{}, marker_color{};
  std::int16_t marker_radius{};
  GeoDrawing drawing(double progress) const;
};

// Immutable, resolved drawing inputs. Evaluating a frame never enters JS and
// never depends on which frame was evaluated previously.
struct GeometryCue {
  static constexpr std::size_t max_bytes = 4 * 1024 * 1024;
  Json document;
  CueKind kind = CueKind::geometry;
  int width{}, height{};
  std::vector<GeoPath> paths;
  std::optional<PathReveal> reveal;
  std::string digest;
  std::size_t frames() const;
  std::size_t layers() const;
  GeoDrawing drawing(std::size_t frame, std::size_t layer) const;
#ifdef WITH_CAIRO
  std::vector<std::vector<VectorCommand>> vector_frames;
  bool paint_vector(std::size_t frame, std::size_t layer, VectorPainter &painter,
                    const std::function<void()> &check = {}) const;
#endif
};

GeometryCue parse_geometry_cue(const std::string &text);
GeometryCue parse_path_reveal(const Json &definition);
GeometryCue load_geometry_cue(const std::filesystem::path &path, const std::string &digest);
// Host APIs interpret this identity relative to the caller's project directory.
std::filesystem::path geometry_cue_path(const std::string &relative);
std::string export_geometry_cue(const std::filesystem::path &path, const std::string &text,
                                CueKind expected = CueKind::geometry);

}
