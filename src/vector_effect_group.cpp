#include "vector_effect_group.h"
#ifdef WITH_CAIRO

#include "vector_painter.h"

std::unique_ptr<VectorPainter> VectorEffectGroup::begin(unsigned width, unsigned height, unsigned padding,
                                                        cairo_t *style, bool mask) {
  const int w = IsolatedEffect::padded_size(width, padding), h = IsolatedEffect::padded_size(height, padding);
  if (!w || !h || w > IsolatedEffect::max_dimension || h > IsolatedEffect::max_dimension) return {};
  auto &surface = mask ? mask_ : color_;
  if (!surface || cairo_image_surface_get_width(surface.get()) != w ||
      cairo_image_surface_get_height(surface.get()) != h)
    surface.reset(cairo_image_surface_create(mask ? CAIRO_FORMAT_A8 : CAIRO_FORMAT_ARGB32, w, h));
  if (cairo_surface_status(surface.get()) != CAIRO_STATUS_SUCCESS) {
    surface.reset();
    return {};
  }

  cairo_surface_set_device_offset(surface.get(), padding, padding);
  auto painter = std::make_unique<VectorPainter>(surface.get(), style);
  if (!vector_clear(painter->context(), 0)) return {};
  return painter;
}

void VectorEffectGroup::filter(const std::string &plugin, const freej_edit::Json &controls, double seconds, double opacity,
                               std::optional<std::uint32_t> tint) {
  effect_.configure(plugin, controls);
  auto *surface = color_.get();
  const unsigned width = cairo_image_surface_get_width(surface), height = cairo_image_surface_get_height(surface);
  cairo_surface_flush(surface);
  auto *pixels = reinterpret_cast<std::uint32_t *>(cairo_image_surface_get_data(surface));
  const auto stride = cairo_image_surface_get_stride(surface) / sizeof(*pixels);
  effect_.apply(pixels, stride, width, height, seconds, opacity, tint, true);
  cairo_surface_mark_dirty(surface);
}

bool VectorEffectGroup::paint(cairo_t *destination, bool masked) const {
  cairo_save(destination);
  // Both surfaces have the same device offset. The parent's existing clip is
  // applied here, after the filter has received its full transparent padding.
  cairo_identity_matrix(destination);
  cairo_set_operator(destination, CAIRO_OPERATOR_OVER);
  cairo_set_source_surface(destination, color_.get(), 0, 0);
  if (masked)
    cairo_mask_surface(destination, mask_.get(), 0, 0);
  else
    cairo_paint(destination);
  cairo_restore(destination);
  return cairo_status(destination) == CAIRO_STATUS_SUCCESS;
}

#endif
