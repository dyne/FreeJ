#pragma once

#include "json.h"
#include <geo_layer.h>
#include <filesystem>

namespace freej_edit {

// Immutable, resolved drawing inputs. Evaluating a frame never enters JS and
// never depends on which frame was evaluated previously.
struct GeometryCue {
  static constexpr std::size_t max_bytes = 4 * 1024 * 1024;
  Json document;
  int width{}, height{};
  std::vector<GeoPath> paths;
  std::string digest;
  std::size_t frames() const;
  std::size_t layers() const;
  GeoDrawing drawing(std::size_t frame, std::size_t layer) const;
};

GeometryCue parse_geometry_cue(const std::string &text);
GeometryCue load_geometry_cue(const std::filesystem::path &path, const std::string &digest);
// Host APIs interpret this identity relative to the caller's project directory.
std::filesystem::path geometry_cue_path(const std::string &relative);
std::string export_geometry_cue(const std::filesystem::path &path, const std::string &text);

}
