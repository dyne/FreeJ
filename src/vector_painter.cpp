#include "vector_painter.h"
#include "rgba_pixels.h"
#ifdef WITH_CAIRO

#include <algorithm>
#include <cmath>
#include <numbers>

namespace {

constexpr VectorOpSpec operations[] = {
  {VectorOp::clear, "clear", 0, 1},
  {VectorOp::color, "color", 1, 4},
  {VectorOp::begin_path, "beginPath", 0, 0},
  {VectorOp::move, "moveTo", 2, 2},
  {VectorOp::line, "lineTo", 2, 2},
  {VectorOp::quadratic, "quadraticCurveTo", 4, 4},
  {VectorOp::cubic, "bezierCurveTo", 6, 6},
  {VectorOp::close_path, "closePath", 0, 0},
  {VectorOp::rect, "rect", 4, 4},
  {VectorOp::arc, "arc", 5, 5},
  {VectorOp::fill, "fill", 0, 4},
  {VectorOp::stroke, "stroke", 0, 4},
  {VectorOp::fill_rect, "fillRect", 4, 4},
  {VectorOp::circle_fill, "circle_fill", 3, 4},
  {VectorOp::translate, "translate", 2, 2},
  {VectorOp::scale, "scale", 2, 2},
  {VectorOp::rotate, "rotate", 1, 1},
  {VectorOp::save, "save", 0, 0},
  {VectorOp::restore, "restore", 0, 0},
  {VectorOp::fill_rule, "setFillRule", 1, 1},
  {VectorOp::line_width, "setLineWidth", 1, 1},
  {VectorOp::line_cap, "setLineCap", 1, 1},
  {VectorOp::push_color, "push_color", 0, 0},
  {VectorOp::pop_color, "pop_color", 0, 0},
  {VectorOp::trim_stroke, "trimStroke", 2, 3},
  {VectorOp::line_join, "setLineJoin", 1, 1},
  {VectorOp::miter_limit, "setMiterLimit", 1, 1},
  {VectorOp::line_dash, "setLineDash", 1, 2},
  {VectorOp::dash_offset, "setDashOffset", 1, 1},
  {VectorOp::transform, "transform", 6, 6},
  {VectorOp::clip, "clip", 0, 0},
  {VectorOp::begin_group, "beginGroup", 0, 0},
  {VectorOp::end_group, "endGroup", 0, 1},
  {VectorOp::begin_mask, "beginMask", 0, 0},
  {VectorOp::end_mask, "endMask", 0, 0},
  {VectorOp::linear_gradient, "beginLinearGradient", 4, 4},
  {VectorOp::radial_gradient, "beginRadialGradient", 6, 6},
  {VectorOp::gradient_stop, "addGradientStop", 2, 2},
  {VectorOp::use_gradient, "useGradient", 0, 0},
  {VectorOp::erase, "erase", 0, 0},
  {VectorOp::blur_mask, "blurMask", 1, 1},
};

bool in_range(double value, double minimum, double maximum) {
  return value >= minimum && value <= maximum;
}

bool packed(double value) {
  return in_range(value, 0, UINT32_MAX) && std::trunc(value) == value;
}

void use_ink(cairo_t *cr, uint32_t rgba) {
  const auto channel = [rgba](unsigned shift) { return ((rgba >> shift) & 0xff) / 255.0; };
  cairo_set_source_rgba(cr, channel(24), channel(16), channel(8), channel(0));
}

// Cairo's save and restore do not include the current path.
class SeparatePath {
public:
  explicit SeparatePath(cairo_t *cr) : cr_(cr), path_(cairo_copy_path(cr)) {
    if (valid()) {
      cairo_save(cr_);
      cairo_new_path(cr_);
    }
  }
  ~SeparatePath() {
    if (valid()) {
      cairo_restore(cr_);
      cairo_new_path(cr_);
      cairo_append_path(cr_, path_);
    }
    cairo_path_destroy(path_);
  }
  bool valid() const { return path_->status == CAIRO_STATUS_SUCCESS; }
private:
  cairo_t *cr_;
  cairo_path_t *path_;
};

bool set_color(cairo_t *cr, const VectorCommand &command) {
  const auto &a = command.args;
  const auto n = command.count;
  if (!n)
    return true;
  if (n == 1 && command.op == VectorOp::color) {
    if (!packed(a[0])) return false;
    use_ink(cr, static_cast<uint32_t>(a[0]));
    return true;
  }
  for (unsigned i = 0; i < n; ++i)
    if (!in_range(a[i], 0, 255)) return false;
  const auto alpha = (n == 2 ? a[1] : n == 4 ? a[3] : 255) / 255.0;
  cairo_set_source_rgba(cr, a[0] / 255.0, a[n < 3 ? 0 : 1] / 255.0,
                       a[n < 3 ? 0 : 2] / 255.0, alpha);
  return true;
}

bool valid_matrix(cairo_t *cr) {
  cairo_matrix_t m;
  cairo_get_matrix(cr, &m);
  for (double n : {m.xx, m.xy, m.yx, m.yy, m.x0, m.y0})
    if (!in_range(n, -1e6, 1e6)) return false;
  return true;
}

// Use transparent samples beyond the extent and rolling sums so the cost
// is independent of the radius. Keep both passes in row order.
void blur_mask_rows(const std::uint8_t *source, int stride, std::uint8_t *target,
                    int width, int height, int radius) {
  const int divisor = 2 * radius + 1;
  for (int y = 0; y < height; ++y) {
    const auto *from = source + std::size_t(y) * stride;
    auto *to = target + std::size_t(y) * width;
    int sum = 0;
    for (int x = 0; x <= std::min(radius, width - 1); ++x) sum += from[x];
    for (int x = 0; x < width; ++x) {
      to[x] = (sum + divisor / 2) / divisor;
      if (x - radius >= 0) sum -= from[x - radius];
      if (x + radius + 1 < width) sum += from[x + radius + 1];
    }
  }
}

void blur_mask_columns(const std::uint8_t *source, std::uint8_t *target, int stride,
                       int width, int height, int radius, std::vector<int> &sums) {
  const int divisor = 2 * radius + 1;
  std::fill(sums.begin(), sums.end(), 0);
  for (int y = 0; y <= std::min(radius, height - 1); ++y) {
    const auto *row = source + std::size_t(y) * width;
    for (int x = 0; x < width; ++x) sums[x] += row[x];
  }
  for (int y = 0; y < height; ++y) {
    auto *to = target + std::size_t(y) * stride;
    for (int x = 0; x < width; ++x) to[x] = (sums[x] + divisor / 2) / divisor;
    if (y - radius >= 0) {
      const auto *row = source + std::size_t(y - radius) * width;
      for (int x = 0; x < width; ++x) sums[x] -= row[x];
    }
    if (y + radius + 1 < height) {
      const auto *row = source + std::size_t(y + radius + 1) * width;
      for (int x = 0; x < width; ++x) sums[x] += row[x];
    }
  }
}

} // namespace

std::span<const VectorOpSpec> vector_ops() { return operations; }
const VectorOpSpec &vector_spec(VectorOp op) { return operations[static_cast<unsigned>(op)]; }

std::optional<double> vector_style_value(VectorOp op, std::string_view name) {
  if (op == VectorOp::fill_rule) {
    if (name == "nonzero") return CAIRO_FILL_RULE_WINDING;
    if (name == "evenodd") return CAIRO_FILL_RULE_EVEN_ODD;
  } else if (op == VectorOp::line_cap) {
    if (name == "butt") return CAIRO_LINE_CAP_BUTT;
    if (name == "round") return CAIRO_LINE_CAP_ROUND;
    if (name == "square") return CAIRO_LINE_CAP_SQUARE;
  } else if (op == VectorOp::line_join) {
    if (name == "miter") return CAIRO_LINE_JOIN_MITER;
    if (name == "round") return CAIRO_LINE_JOIN_ROUND;
    if (name == "bevel") return CAIRO_LINE_JOIN_BEVEL;
  }
  return {};
}


VectorPainter::VectorPainter(cairo_surface_t *surface, cairo_t *style)
  : cr_(cairo_create(surface), cairo_destroy) {
  if (!style || !ok()) return;
  auto *cr = context();
  cairo_matrix_t matrix;
  cairo_get_matrix(style, &matrix);
  cairo_set_matrix(cr, &matrix);
  cairo_set_source(cr, cairo_get_source(style));
  cairo_set_line_width(cr, cairo_get_line_width(style));
  cairo_set_line_cap(cr, cairo_get_line_cap(style));
  cairo_set_line_join(cr, cairo_get_line_join(style));
  cairo_set_miter_limit(cr, cairo_get_miter_limit(style));
  cairo_set_fill_rule(cr, cairo_get_fill_rule(style));
  cairo_set_antialias(cr, cairo_get_antialias(style));
  cairo_set_operator(cr, cairo_get_operator(style));
  const auto count = cairo_get_dash_count(style);
  if (count) {
    std::vector<double> dash(count);
    double offset = 0;
    cairo_get_dash(style, dash.data(), &offset);
    cairo_set_dash(cr, dash.data(), count, offset);
  }
}

bool VectorPainter::ok() const {
  return cairo_status(context()) == CAIRO_STATUS_SUCCESS &&
         cairo_surface_status(cairo_get_target(context())) == CAIRO_STATUS_SUCCESS;
}

bool VectorPainter::charge(std::size_t cost) {
  constexpr std::size_t limit = 1u << 20;
  if (cost > limit - work_) return false;
  work_ += cost;
  return true;
}

bool VectorPainter::stroke_path(const GeoPath &path, double progress, GeoPath::Point offset,
                                std::optional<uint32_t> ink) {
  return charge(path_work_ + path.segments().size()) &&
      vector_stroke_path(context(), path, progress, offset, ink);
}


bool VectorPainter::trim_stroke(double start, double end, double phase) {
  if (!std::isfinite(start) || !std::isfinite(end) || !std::isfinite(phase))
    return false;
  auto *cr = context();
  start = std::clamp(start, 0.0, 1.0);
  end = std::clamp(end, 0.0, 1.0);
  if (start == end) {
    cairo_new_path(cr);
    return ok();
  }
  if (std::abs(start - end) == 1) {
    cairo_stroke(cr);
    return ok();
  }
  const std::unique_ptr<cairo_path_t, decltype(&cairo_path_destroy)> cairo_path(cairo_copy_path(cr), cairo_path_destroy);
  if (cairo_path->status != CAIRO_STATUS_SUCCESS || cairo_path->num_data > 4 * int(GeoPath::max_segments))
    return false;
  GeoPath measured;
  const auto point = [&](int i) {
    const auto &p = cairo_path->data[i].point;
    return GeoPath::Point{p.x, p.y};
  };
  const auto valid = [](GeoPath::Point p) {
    return in_range(p.x, GeoPath::min_coordinate, GeoPath::max_coordinate) &&
           in_range(p.y, GeoPath::min_coordinate, GeoPath::max_coordinate);
  };
  for (int i = 0; i < cairo_path->num_data; i += cairo_path->data[i].header.length) {
    const auto &part = cairo_path->data[i].header;
    for (int n = 1; n < part.length; ++n)
      if (!valid(point(i + n))) return false;
    switch (part.type) {
      case CAIRO_PATH_MOVE_TO: measured.move_to(point(i + 1)); break;
      case CAIRO_PATH_LINE_TO:
        if (!measured.line_to(point(i + 1))) return false;
        break;
      case CAIRO_PATH_CURVE_TO:
        if (!measured.cubic_to(point(i + 1), point(i + 2), point(i + 3))) return false;
        break;
      case CAIRO_PATH_CLOSE_PATH:
        if (!measured.close()) return false;
        break;
    }
  }
  if (!charge(measured.segments().size())) return false;
  const auto trimmed = measured.trim(start, end, phase);
  if (!trimmed) return false;
  cairo_new_path(cr);
  return vector_stroke_path(cr, *trimmed, 1, {}, {});
}

bool VectorPainter::begin_group(bool mask) {
  if (group_count_ == groups_.size() ||
      (mask && (!group_count_ || groups_[group_count_ - 1].mask)))
    return false;
  groups_[group_count_++] = {depth_, mask};
  cairo_push_group_with_content(context(), mask ? CAIRO_CONTENT_ALPHA : CAIRO_CONTENT_COLOR_ALPHA);
  return ok();
}

bool VectorPainter::end_group(bool mask, double opacity) {
  if (!group_count_ || groups_[group_count_ - 1].mask != mask ||
      groups_[group_count_ - 1].depth != depth_ || !in_range(opacity, 0, 1))
    return false;
  auto *cr = context();
  const std::unique_ptr<cairo_pattern_t, decltype(&cairo_pattern_destroy)> group(cairo_pop_group(cr), cairo_pattern_destroy);
  --group_count_;
  if (cairo_pattern_status(group.get()) != CAIRO_STATUS_SUCCESS) return false;
  cairo_save(cr);
  cairo_set_source(cr, group.get());
  cairo_set_operator(cr, mask ? CAIRO_OPERATOR_DEST_IN : CAIRO_OPERATOR_OVER);
  cairo_paint_with_alpha(cr, opacity);
  cairo_restore(cr);
  return ok();
}

bool VectorPainter::gradient_stop(double position, double rgba) {
  if (!gradient_ || stops_ == 32 || !in_range(position, last_stop_, 1) || !packed(rgba))
    return false;
  const auto ink = static_cast<uint32_t>(rgba);
  const auto channel = [ink](unsigned shift) { return ((ink >> shift) & 255) / 255.0; };
  cairo_pattern_add_color_stop_rgba(gradient_.get(), position, channel(24), channel(16), channel(8), channel(0));
  last_stop_ = position;
  ++stops_;
  return cairo_pattern_status(gradient_.get()) == CAIRO_STATUS_SUCCESS;
}

bool VectorPainter::blur_mask(double amount) {
  if (!group_count_ || !groups_[group_count_ - 1].mask ||
      !in_range(amount, 0, 128) || amount != std::trunc(amount))
    return false;
  const int radius = static_cast<int>(amount);
  if (!radius) return true;
  auto *surface = cairo_get_group_target(context());
  if (cairo_surface_get_type(surface) != CAIRO_SURFACE_TYPE_IMAGE ||
      cairo_image_surface_get_format(surface) != CAIRO_FORMAT_A8)
    return false;
  const int width = cairo_image_surface_get_width(surface), height = cairo_image_surface_get_height(surface);
  const auto pixels = std::size_t(width) * height;
  constexpr std::size_t budget = 64 * 1024 * 1024;
  if (pixels > budget - blur_pixels_) return false;
  blur_pixels_ += pixels;
  if (!pixels) return true;

  std::vector<std::uint8_t> scratch(pixels);
  std::vector<int> sums(width);
  cairo_surface_flush(surface);
  auto *mask = cairo_image_surface_get_data(surface);
  const int stride = cairo_image_surface_get_stride(surface);
  for (int pass = 0; pass < 2; ++pass) {
    blur_mask_rows(mask, stride, scratch.data(), width, height, radius);
    blur_mask_columns(scratch.data(), mask, stride, width, height, radius, sums);
  }
  cairo_surface_mark_dirty(surface);
  return ok();
}

bool VectorPainter::apply(const VectorCommand &command) {
  auto *cr = context();
  const auto &a = command.args;
  const auto count = command.count;
  const auto &spec = vector_spec(command.op);
  if (!ok() || count < spec.min_args || count > spec.max_args)
    return false;
  const auto coordinate_count = command.op == VectorOp::circle_fill ? 3 :
      command.op == VectorOp::arc ? 3 : count;
  switch (command.op) {
    case VectorOp::move: case VectorOp::line: case VectorOp::quadratic: case VectorOp::cubic:
    case VectorOp::rect: case VectorOp::arc: case VectorOp::fill_rect: case VectorOp::circle_fill:
    case VectorOp::translate: case VectorOp::scale: case VectorOp::rotate: case VectorOp::transform:
    case VectorOp::linear_gradient: case VectorOp::radial_gradient:
      for (unsigned i = 0; i < coordinate_count; ++i)
        if (!in_range(a[i], GeoPath::min_coordinate, GeoPath::max_coordinate)) return false;
      break;
    default: break;
  }
  // Operations that temporarily replace the current path copy its Cairo commands.
  switch (command.op) {
    case VectorOp::move: case VectorOp::line: case VectorOp::quadratic: case VectorOp::cubic:
    case VectorOp::close_path: case VectorOp::rect: case VectorOp::arc:
      path_work_ += command.op == VectorOp::arc ? 8 : 1;
      if (!charge(1)) return false;
      break;
    case VectorOp::fill_rect: case VectorOp::circle_fill:
      if (!charge(path_work_ + 1)) return false;
      break;
    case VectorOp::fill: case VectorOp::stroke: case VectorOp::begin_path: case VectorOp::clip: case VectorOp::trim_stroke: case VectorOp::erase:
      if (!charge(path_work_)) return false;
      path_work_ = 0;
      break;
    default: break;
  }
  switch (command.op) {
    case VectorOp::clear:
      return (!count || packed(a[0])) && vector_clear(cr, count ? uint32_t(a[0]) : 0);
    case VectorOp::color:
      return count != 2 && set_color(cr, command) && ok();
    case VectorOp::begin_path: cairo_new_path(cr); break;
    case VectorOp::move: cairo_move_to(cr, a[0], a[1]); break;
    case VectorOp::line: cairo_line_to(cr, a[0], a[1]); break;
    case VectorOp::quadratic: {
      if (!cairo_has_current_point(cr)) return false;
      double x, y;
      cairo_get_current_point(cr, &x, &y);
      cairo_curve_to(cr, x + (a[0] - x) * 2 / 3, y + (a[1] - y) * 2 / 3,
                     a[2] + (a[0] - a[2]) * 2 / 3, a[3] + (a[1] - a[3]) * 2 / 3, a[2], a[3]);
      break;
    }
    case VectorOp::cubic:
      if (!cairo_has_current_point(cr)) return false;
      cairo_curve_to(cr, a[0], a[1], a[2], a[3], a[4], a[5]); break;
    case VectorOp::close_path: cairo_close_path(cr); break;
    case VectorOp::rect: cairo_rectangle(cr, a[0], a[1], a[2], a[3]); break;
    case VectorOp::arc:
      if (a[2] < 0 || !in_range(a[3], -1024, 1024) || !in_range(a[4], -1024, 1024) ||
          std::abs(a[4] - a[3]) > 2.0 * std::numbers::pi) return false;
      cairo_arc(cr, a[0], a[1], a[2], a[3], a[4]); break;
    case VectorOp::fill:
      if (!set_color(cr, command)) return false;
      cairo_fill(cr); break;
    case VectorOp::stroke:
      if (!set_color(cr, command)) return false;
      cairo_stroke(cr); break;
    case VectorOp::fill_rect: {
      SeparatePath path(cr);
      if (!path.valid()) return false;
      cairo_rectangle(cr, a[0], a[1], a[2], a[3]);
      cairo_fill(cr); break;
    }
    case VectorOp::circle_fill:
      if (a[2] < 0 || (count == 4 && !packed(a[3]))) return false;
      return vector_circle_fill(cr, a[0], a[1], a[2], count == 4 ? std::optional(uint32_t(a[3])) : std::nullopt);
    case VectorOp::translate: cairo_translate(cr, a[0], a[1]); return ok() && valid_matrix(cr);
    case VectorOp::scale:
      if (a[0] == 0 || a[1] == 0) return false;
      cairo_scale(cr, a[0], a[1]); return ok() && valid_matrix(cr);
    case VectorOp::rotate: cairo_rotate(cr, a[0]); return ok() && valid_matrix(cr);
    case VectorOp::save:
      if (depth_ == 64) return false;
      ++depth_; cairo_save(cr); break;
    case VectorOp::restore:
      if (!depth_ || (group_count_ && depth_ == groups_[group_count_ - 1].depth)) return false;
      --depth_; cairo_restore(cr); break;
    case VectorOp::fill_rule:
      if (a[0] != double(CAIRO_FILL_RULE_WINDING) && a[0] != double(CAIRO_FILL_RULE_EVEN_ODD)) return false;
      cairo_set_fill_rule(cr, static_cast<cairo_fill_rule_t>(a[0])); break;
    case VectorOp::line_width:
      if (!in_range(a[0], 0, 32767)) return false;
      cairo_set_line_width(cr, a[0]); break;
    case VectorOp::line_cap:
      if (a[0] != double(CAIRO_LINE_CAP_BUTT) && a[0] != double(CAIRO_LINE_CAP_ROUND) &&
          a[0] != double(CAIRO_LINE_CAP_SQUARE)) return false;
      cairo_set_line_cap(cr, static_cast<cairo_line_cap_t>(a[0])); break;
    case VectorOp::push_color:
      saved_ink_.reset(cairo_pattern_reference(cairo_get_source(cr))); break;
    case VectorOp::pop_color:
      if (!saved_ink_) return false;
      cairo_set_source(cr, saved_ink_.get());
      saved_ink_.reset(); break;
    case VectorOp::trim_stroke: return trim_stroke(a[0], a[1], a[2]);
    case VectorOp::line_join:
      if (!in_range(a[0], 0, 2) || std::trunc(a[0]) != a[0]) return false;
      cairo_set_line_join(cr, static_cast<cairo_line_join_t>(a[0])); break;
    case VectorOp::miter_limit:
      if (!in_range(a[0], 1, 1024)) return false;
      cairo_set_miter_limit(cr, a[0]); break;
    case VectorOp::line_dash: {
      if (!in_range(a[1], -1e9, 1e9) || command.dashes.size() > 32) return false;
      bool positive = false;
      for (double dash : command.dashes) {
        if (!in_range(dash, 0, 32767)) return false;
        positive |= dash > 0;
      }
      if (!positive && !command.dashes.empty()) return false;
      cairo_set_dash(cr, command.dashes.data(), command.dashes.size(), a[1]);
      break;
    }
    case VectorOp::dash_offset: {
      if (!in_range(a[0], -1e9, 1e9)) return false;
      const auto count = cairo_get_dash_count(cr);
      std::vector<double> dash(count);
      cairo_get_dash(cr, dash.data(), nullptr);
      if (count) cairo_set_dash(cr, dash.data(), count, a[0]);
      break;
    }
    case VectorOp::transform: {
      cairo_matrix_t matrix;
      cairo_matrix_init(&matrix, a[0], a[1], a[2], a[3], a[4], a[5]);
      cairo_transform(cr, &matrix);
      return ok() && valid_matrix(cr);
    }
    case VectorOp::clip: cairo_clip(cr); break;
    case VectorOp::begin_group: return begin_group(false);
    case VectorOp::end_group: return end_group(false, count ? a[0] : 1);
    case VectorOp::begin_mask: return begin_group(true);
    case VectorOp::end_mask: return end_group(true, 1);
    case VectorOp::linear_gradient:
      if (gradient_ || (a[0] == a[2] && a[1] == a[3])) return false;
      gradient_.reset(cairo_pattern_create_linear(a[0], a[1], a[2], a[3])); break;
    case VectorOp::radial_gradient:
      if (gradient_ || a[2] < 0 || a[5] < 0 || (a[0] == a[3] && a[1] == a[4] && a[2] == a[5]))
        return false;
      gradient_.reset(cairo_pattern_create_radial(a[0], a[1], a[2], a[3], a[4], a[5])); break;
    case VectorOp::gradient_stop: return gradient_stop(a[0], a[1]);
    case VectorOp::use_gradient:
      if (!gradient_ || stops_ < 2) return false;
      cairo_pattern_set_extend(gradient_.get(), CAIRO_EXTEND_PAD);
      cairo_set_source(cr, gradient_.get());
      gradient_.reset();
      stops_ = 0;
      last_stop_ = 0;
      break;
    case VectorOp::erase:
      cairo_save(cr);
      cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
      cairo_fill(cr);
      cairo_restore(cr);
      break;
    case VectorOp::blur_mask: return blur_mask(a[0]);
  }
  return ok() && (!gradient_ || cairo_pattern_status(gradient_.get()) == CAIRO_STATUS_SUCCESS);
}

bool vector_stroke_path(cairo_t *cr, const GeoPath &path, double progress, GeoPath::Point offset,
                        std::optional<uint32_t> ink) {
  if (!(progress >= 0.0 && progress <= 1.0))
    return false;
  const auto &segments = path.segments();
  if (progress == 0.0 || segments.empty())
    return true;
  const auto sample = path.sample(progress);
  if (!path.prefix_fits(sample, offset))
    return false;
  SeparatePath isolated(cr);
  if (!isolated.valid())
    return false;
  if (ink) use_ink(cr, *ink);
  for (std::size_t i = 0; i <= sample.segment; ++i) {
    const auto &segment = segments[i];
    if (segment.starts_contour)
      cairo_move_to(cr, segment.from.x + offset.x, segment.from.y + offset.y);
    if (segment.closes_contour && (i < sample.segment || progress >= segment.end_distance / path.length()))
      cairo_close_path(cr);
    else {
      const auto to = i == sample.segment ? sample.point : segment.to;
      cairo_line_to(cr, to.x + offset.x, to.y + offset.y);
    }
  }
  cairo_stroke(cr);
  return cairo_status(cr) == CAIRO_STATUS_SUCCESS;
}

bool vector_clear(cairo_t *cr, std::optional<uint32_t> ink) {
  cairo_save(cr);
  cairo_reset_clip(cr);
  cairo_set_operator(cr, ink && (*ink & 255) == 0 ? CAIRO_OPERATOR_CLEAR : CAIRO_OPERATOR_SOURCE);
  if (ink) use_ink(cr, *ink);
  cairo_paint(cr);
  cairo_restore(cr);
  return cairo_status(cr) == CAIRO_STATUS_SUCCESS;
}

bool vector_circle_fill(cairo_t *cr, double x, double y, double radius, std::optional<uint32_t> ink) {
  SeparatePath isolated(cr);
  if (!isolated.valid())
    return false;
  if (ink) use_ink(cr, *ink);
  cairo_arc(cr, x, y, radius, 0.0, 2.0 * std::numbers::pi);
  cairo_fill(cr);
  return cairo_status(cr) == CAIRO_STATUS_SUCCESS;
}

void vector_pixels_straight(uint32_t *pixels, std::size_t count) {
  for (std::size_t i = 0; i < count; ++i)
    pixels[i] = freej_pixels::unassociate(pixels[i]);
}

#endif
