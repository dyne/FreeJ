/*  FreeJ
 *  (c) Copyright 2009 Denis Roio <jaromil@dyne.org>
 *
 * This source code  is free software; you can  redistribute it and/or
 * modify it under the terms of the GNU Public License as published by
 * the Free Software  Foundation; either version 3 of  the License, or
 * (at your option) any later version.
 *
 * This source code is distributed in the hope that it will be useful,
 * but  WITHOUT ANY  WARRANTY; without  even the  implied  warranty of
 * MERCHANTABILITY or FITNESS FOR  A PARTICULAR PURPOSE.  Please refer
 * to the GNU Public License for more details.
 *
 * You should  have received  a copy of  the GNU Public  License along
 * with this source code; if  not, write to: Free Software Foundation,
 * Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 *
 */

#include <config.h>

#ifdef WITH_CAIRO
#include <jutils.h>
#include <context.h>


#include <cairo_layer.h>

#include <jsparser_data.h>
#include <factory.h>
#include <cstring>
#include <numbers>

// our objects are allowed to be created trough the factory engine
FACTORY_REGISTER_INSTANTIATOR(Layer, CairoLayer, VectorLayer, cairo);

CairoColor::CairoColor(cairo_t *cai) :Color() {
  r = 0.;
  g = 0.;
  b = 0.;
  a = 255.;
  cairo = cai;
}
CairoColor::~CairoColor() { }
void CairoColor::set() {
  double sr = r / 255.;
  double sg = g / 255.;
  double sb = b / 255.;
  double sa = a / 255.;
  func("Color::set r[%.2f] g[%.2f] b[%.2f] a[%.2f]",sr,sg,sb,sa);
  cairo_set_source_rgba(cairo, sr, sg, sb, sa);
};

CairoLayer::CairoLayer()
  :Layer() {


  surf = NULL;
  cairo = NULL;
  color = NULL;
  saved_color = NULL;

  set_name("VEC");
  set_filename("/vector layer");
  jsclass = &vector_layer_class;
}

CairoLayer::~CairoLayer() {
  stop();
  delete color;
  delete saved_color;
  if (cairo) cairo_destroy(cairo);
  if (surf) cairo_surface_destroy(surf);
}

bool CairoLayer::_init() {
  std::lock_guard lock(drawing_mutex_);
  snapshot_.resize(geo.pixelsize);
  surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, geo.w, geo.h);
  cairo = cairo_create(surf);
  if (cairo_status(cairo) != CAIRO_STATUS_SUCCESS)
    return false;

  color = new CairoColor(cairo);
  opened = true;
  return true;
}

void *CairoLayer::feed() {
  std::lock_guard lock(drawing_mutex_);
  if (!surf || !opened)
    return nullptr;
  cairo_surface_flush(surf);
  const auto *pixels = cairo_image_surface_get_data(surf);
  const auto stride = cairo_image_surface_get_stride(surf);
  // The worker may apply filters to this snapshot after releasing the canvas lock.
  const auto row_bytes = std::size_t(geo.w) * sizeof(uint32_t);
  for (int y = 0; y < geo.h; ++y)
    std::memcpy(snapshot_.data() + std::size_t(y) * geo.w, pixels + std::size_t(y) * stride, row_bytes);
  return snapshot_.data();
}

bool CairoLayer::open(const char *file) {
  /* we don't need this */
  return true;
}

void CairoLayer::close() {
  /* neither this */
  return;
}

///////////////////////////////////////////////
// public methods exported to language bindings

// Cairo API
void CairoLayer::save() { cairo_save(cairo); }
void CairoLayer::restore() { cairo_restore(cairo); }
void CairoLayer::new_path() { cairo_new_path(cairo); }
void CairoLayer::close_path() { cairo_close_path(cairo); }
void CairoLayer::scale(double xx, double yy) {
  func("%s :: x[%.2f] y[%.2f]", __FUNCTION__, xx, yy);
  cairo_scale(cairo, xx, yy); }
void CairoLayer::rotate(double angle) { cairo_rotate(cairo, angle); }
void CairoLayer::translate(int xx, int yy) {
  func("%s :: x[%.2f] y[%.2f]", __FUNCTION__, xx, yy);
  cairo_translate(cairo, xx, yy);
}
void CairoLayer::move_to(double xx, double yy) { 
  func("%s :: x[%.2f] y[%.2f]", __FUNCTION__, xx, yy);
  cairo_move_to(cairo, xx, yy);
}
void CairoLayer::line_to(double xx, double yy) {
  func("%s :: x[%.2f] y[%.2f]", __FUNCTION__, xx, yy);
  cairo_line_to(cairo, xx, yy);
}
void CairoLayer::curve_to(int x1, int y1, int x2, int y2, int x3, int y3) {
    cairo_curve_to(cairo, x1, y1, x2, y2, x3, y3); }
void CairoLayer::arc(double xc, double yc, double radius, double angle1, double angle2) {
  cairo_arc(cairo, xc, yc, radius, angle1, angle2); }
void CairoLayer::rect(double x1, double y1, double x2, double y2) {
  cairo_rectangle(cairo, x1, y1, x2, y2);
}
namespace {

void use_packed_color(cairo_t *cr, std::optional<uint32_t> ink) {
  if (!ink)
    return;
  const auto channel = [rgba = *ink](unsigned shift) { return ((rgba >> shift) & 0xff) / 255.0; };
  cairo_set_source_rgba(cr, channel(24), channel(16), channel(8), channel(0));
}

// Cairo's save/restore does not include its current path.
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

} // namespace

void CairoLayer::fill() {
  std::lock_guard lock(drawing_mutex_);
  cairo_fill(cairo);
}
void CairoLayer::stroke() {
  std::lock_guard lock(drawing_mutex_);
  cairo_stroke(cairo);
}

bool CairoLayer::stroke_path(const GeoPath &path, double progress, GeoPath::Point offset,
                              std::optional<uint32_t> ink) {
  if (!(progress >= 0.0 && progress <= 1.0))
    return false;
  const auto &segments = path.segments();
  if (progress == 0.0 || segments.empty())
    return true;
  const auto sample = path.sample(progress);
  if (!path.prefix_fits(sample, offset))
    return false;

  std::lock_guard lock(drawing_mutex_);
  SeparatePath isolated(cairo);
  if (!isolated.valid())
    return false;
  use_packed_color(cairo, ink);
  for (std::size_t i = 0; i <= sample.segment; ++i) {
    const auto &segment = segments[i];
    if (segment.starts_contour)
      cairo_move_to(cairo, segment.from.x + offset.x, segment.from.y + offset.y);
    if (segment.closes_contour && (i < sample.segment || progress >= segment.end_distance / path.length()))
      cairo_close_path(cairo);
    else {
      const auto to = i == sample.segment ? sample.point : segment.to;
      cairo_line_to(cairo, to.x + offset.x, to.y + offset.y);
    }
  }
  cairo_stroke(cairo);
  return cairo_status(cairo) == CAIRO_STATUS_SUCCESS;
}

bool CairoLayer::clear(std::optional<uint32_t> ink) {
  std::lock_guard lock(drawing_mutex_);
  cairo_save(cairo);
  cairo_reset_clip(cairo);
  use_packed_color(cairo, ink);
  cairo_set_operator(cairo, CAIRO_OPERATOR_SOURCE);
  cairo_paint(cairo);
  cairo_restore(cairo);
  return cairo_status(cairo) == CAIRO_STATUS_SUCCESS;
}

bool CairoLayer::circle_fill(double x, double y, double radius, std::optional<uint32_t> ink) {
  std::lock_guard lock(drawing_mutex_);
  SeparatePath isolated(cairo);
  if (!isolated.valid())
    return false;
  use_packed_color(cairo, ink);
  cairo_arc(cairo, x, y, radius, 0.0, 2.0 * std::numbers::pi);
  cairo_fill(cairo);
  return cairo_status(cairo) == CAIRO_STATUS_SUCCESS;
}
void CairoLayer::set_line_width(double wid) { cairo_set_line_width(cairo, wid); }
int CairoLayer::get_line_width() { return cairo_get_line_width(cairo); }

// Mozilla's GFX compatibility API
void CairoLayer::quad_curve_to(double x1, double y1, double x2, double y2) {
  double xc, yc;
  cairo_get_current_point(cairo, &xc, &yc);
  cairo_curve_to(cairo,
		 (xc + x1 * 2.0) / 3.0,
		 (yc + y1 * 2.0) / 3.0,
		 (x1 * 2.0 + x2) / 3.0,
		 (y1 * 2.0 + y2) / 3.0,
		 x2, y2);
}

void CairoLayer::fill_rect(double x1, double y1, double x2, double y2) {
  std::lock_guard lock(drawing_mutex_);
  cairo_save(cairo);
  cairo_rectangle(cairo, x1, y1, x2, y2);
  cairo_fill(cairo);
  cairo_restore(cairo);
}

// Color facilities

void CairoLayer::push_color() {
  if(saved_color) {
    warning("previously saved color lost");
    delete saved_color;
  }
  saved_color = color;
  color = new CairoColor(cairo);
}
void CairoLayer::pop_color() {
  if(!saved_color) {
    warning("no previourly saved color found");
    return;
  } 
  delete color;
  color = saved_color;
  saved_color = NULL;
  func("popped back color: r[%.2f] g[%.2f] b[%.2f] a[%.2f]",
       color->r, color->g, color->b, color->a);
}

#endif
