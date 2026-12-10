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
  fill_rule, line_width, line_cap, push_color, pop_color,
  trim_stroke, line_join, miter_limit, line_dash, dash_offset,
  transform, clip, begin_group, end_group, begin_mask, end_mask,
  linear_gradient, radial_gradient, gradient_stop, use_gradient, erase, blur_mask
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
  std::vector<double> dashes;
};

class VectorPainter {
public:
  explicit VectorPainter(cairo_surface_t *surface, cairo_t *style = nullptr);
  cairo_t *context() const { return cr_.get(); }
  bool apply(const VectorCommand &command);
  bool stroke_path(const GeoPath &, double progress, GeoPath::Point offset, std::optional<uint32_t> ink);
  bool ok() const;
  bool complete() const { return ok() && depth_ == 0 && !group_count_ && !gradient_; }

private:
  bool charge(std::size_t cost);
  bool begin_group(bool mask);
  bool end_group(bool mask, double opacity);
  bool trim_stroke(double start, double end, double phase);
  bool gradient_stop(double position, double rgba);
  bool blur_mask(double radius);
  std::size_t path_work_ = 0, work_ = 0, blur_pixels_ = 0;
  std::unique_ptr<cairo_t, decltype(&cairo_destroy)> cr_;
  unsigned depth_ = 0;
  struct Group { unsigned depth; bool mask; };
  std::array<Group, 4> groups_{};
  unsigned group_count_ = 0;
  std::unique_ptr<cairo_pattern_t, decltype(&cairo_pattern_destroy)> gradient_{nullptr, cairo_pattern_destroy};
  unsigned stops_ = 0;
  double last_stop_ = 0;
  std::unique_ptr<cairo_pattern_t, decltype(&cairo_pattern_destroy)> saved_ink_{nullptr, cairo_pattern_destroy};
};

bool vector_stroke_path(cairo_t *, const GeoPath &, double progress, GeoPath::Point offset,
                        std::optional<uint32_t> ink);
bool vector_circle_fill(cairo_t *, double x, double y, double radius, std::optional<uint32_t> ink);
bool vector_clear(cairo_t *, std::optional<uint32_t> ink);
void vector_pixels_straight(uint32_t *pixels, std::size_t count);

#endif
