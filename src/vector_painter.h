#pragma once

#include <config.h>
#ifdef WITH_CAIRO

#include <geo_path.h>
#include <cairo.h>
#include <array>
#include <memory>
#include <optional>
#include <span>
#include <string_view>

enum class VectorOp {
  clear, color, begin_path, move, line, quadratic, cubic, close_path, rect, arc,
  fill, stroke, fill_rect, circle_fill, translate, scale, rotate, save, restore,
  fill_rule, line_width, line_cap, push_color, pop_color
};

struct VectorOpSpec {
  VectorOp op;
  std::string_view name;
  unsigned min_args, max_args;
};

std::span<const VectorOpSpec> vector_ops();
const VectorOpSpec &vector_spec(VectorOp op);
std::optional<double> vector_style_value(VectorOp op, std::string_view name);

struct VectorCommand {
  VectorOp op;
  std::array<double, 6> args{};
  unsigned count = 0;
};

class VectorPainter {
public:
  explicit VectorPainter(cairo_surface_t *surface, cairo_t *style = nullptr);
  cairo_t *context() const { return cr_.get(); }
  bool apply(const VectorCommand &command);
  bool stroke_path(const GeoPath &, double progress, GeoPath::Point offset, std::optional<uint32_t> ink);
  bool ok() const;
  bool complete() const { return ok() && depth_ == 0; }

private:
  bool charge(std::size_t cost);
  std::size_t path_work_ = 0, work_ = 0;
  std::unique_ptr<cairo_t, decltype(&cairo_destroy)> cr_;
  unsigned depth_ = 0;
  std::unique_ptr<cairo_pattern_t, decltype(&cairo_pattern_destroy)> saved_ink_{nullptr, cairo_pattern_destroy};
};

bool vector_stroke_path(cairo_t *, const GeoPath &, double progress, GeoPath::Point offset,
                        std::optional<uint32_t> ink);
bool vector_circle_fill(cairo_t *, double x, double y, double radius, std::optional<uint32_t> ink);
bool vector_clear(cairo_t *, std::optional<uint32_t> ink);
void vector_pixels_straight(uint32_t *pixels, std::size_t count);

#endif
