#include "vector_effect_group.h"
#ifdef WITH_CAIRO

#include "rgba_pixels.h"
#include "vector_painter.h"
#include <frei0r_freej.h>
#include <stdexcept>

unsigned VectorEffectGroup::padded_size(unsigned size, unsigned padding) {
  return (size + 2 * padding + 7) & ~7u;
}

std::unique_ptr<VectorPainter> VectorEffectGroup::begin(unsigned width, unsigned height, unsigned padding,
                                                        cairo_t *style, bool mask) {
  const int w = padded_size(width, padding), h = padded_size(height, padding);
  if (!w || !h || w > max_dimension || h > max_dimension) return {};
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
  if (effect_.plugin == plugin)
    freej_edit::script_parameters(effect_, controls);
  else
    effect_ = freej_edit::script_effect(plugin, controls, 1);

  auto *surface = color_.get();
  const unsigned width = cairo_image_surface_get_width(surface), height = cairo_image_surface_get_height(surface);
  auto instance = freej_edit::effect_instance(effect_, width, height);
  if (!instance) throw std::runtime_error("could not construct VectorLayer group filter");
  freej_edit::effect_parameters(effect_, *instance, {});

  cairo_surface_flush(surface);
  auto *data = cairo_image_surface_get_data(surface);
  const auto stride = cairo_image_surface_get_stride(surface);
  input_.resize(std::size_t(width) * height);
  auto *bytes = reinterpret_cast<std::uint8_t *>(input_.data());
  for (unsigned y = 0; y < height; ++y) {
    const auto *row = reinterpret_cast<const std::uint32_t *>(data + std::size_t(y) * stride);
    for (unsigned x = 0; x < width; ++x, bytes += 4) {
      // The frei0r adapter expects straight BGRA bytes. Coverage filters use
      // opaque grayscale because some plugins (including IIRblur) copy alpha.
      if (tint) {
        bytes[0] = bytes[1] = bytes[2] = row[x] >> 24;
        bytes[3] = 255;
      } else {
        const auto pixel = freej_pixels::unassociate(row[x]);
        bytes[0] = pixel;
        bytes[1] = pixel >> 8;
        bytes[2] = pixel >> 16;
        bytes[3] = pixel >> 24;
      }
    }
  }

  const Frei0rFrame input{input_.data(), width, height};
  const auto *pixels = instance->process_frames_at(seconds, &input, 1);
  if (!pixels) throw std::runtime_error("VectorLayer group filter did not produce a frame");
  const auto *output = reinterpret_cast<const std::uint8_t *>(pixels);
  for (unsigned y = 0; y < height; ++y) {
    auto *row = reinterpret_cast<std::uint32_t *>(data + std::size_t(y) * stride);
    for (unsigned x = 0; x < width; ++x, output += 4) {
      const auto pixel = tint
        ? (*tint >> 8) | (std::uint32_t((output[2] * (*tint & 255) + 127) / 255) << 24)
        : std::uint32_t(output[3]) << 24 | std::uint32_t(output[2]) << 16 |
          std::uint32_t(output[1]) << 8 | output[0];
      const auto alpha = static_cast<std::uint32_t>((pixel >> 24) * opacity + 0.5);
      row[x] = freej_pixels::associate((pixel & 0x00ffffff) | (alpha << 24));
    }
  }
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
