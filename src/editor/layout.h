#pragma once
#include "json.h"
#include "review_inputs.h"
#include <SDL3/SDL.h>
#include <filesystem>
#include <memory>

namespace freej_edit {
using LayoutSurface = std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)>;
struct LayoutFrame {
  LayoutSurface surface;
  Json report;
  std::vector<std::filesystem::path> assets;
};
LayoutFrame shape_layout(const Json &scene,const std::filesystem::path &asset_dir,
    bool render_pixels=true,ReviewInputs *review_inputs=nullptr);
void save_layout(const LayoutFrame &frame, const std::string &path);
}
