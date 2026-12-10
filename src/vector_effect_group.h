#pragma once

#include <config.h>
#ifdef WITH_CAIRO

#include <cairo.h>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "isolated_effect.h"

class VectorPainter;

// One pair of temporary images per layer. Callbacks and filter dispatch are
// synchronous and the render worker only reads the published layer surface.
class VectorEffectGroup {
public:
  std::unique_ptr<VectorPainter> begin(unsigned width, unsigned height, unsigned padding,
                                       cairo_t *style, bool mask = false);
  void filter(const std::string &plugin, const freej_edit::Json &controls, double seconds, double opacity,
              std::optional<std::uint32_t> tint);
  bool paint(cairo_t *destination, bool masked) const;

private:
  using Surface = std::unique_ptr<cairo_surface_t, decltype(&cairo_surface_destroy)>;
  Surface color_{nullptr, cairo_surface_destroy}, mask_{nullptr, cairo_surface_destroy};
  IsolatedEffect effect_;
};

#endif
