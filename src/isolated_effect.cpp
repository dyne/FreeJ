#include "isolated_effect.h"

#include "rgba_pixels.h"
#include <frei0r_freej.h>
#include <stdexcept>

unsigned IsolatedEffect::padded_size(unsigned size, unsigned padding) {
  return (size + 2 * padding + 7) & ~7u;
}

void IsolatedEffect::configure(const std::string &plugin, const freej_edit::Json &controls) {
  if (effect_.plugin == plugin)
    freej_edit::script_parameters(effect_, controls);
  else
    effect_ = freej_edit::script_effect(plugin, controls, 1);
}

void IsolatedEffect::apply(std::uint32_t *pixels, std::size_t stride, unsigned width, unsigned height,
                           double seconds, double opacity, std::optional<std::uint32_t> tint,
                           bool premultiplied) {
  auto instance = freej_edit::effect_instance(effect_, width, height);
  if (!instance) throw std::runtime_error("could not construct isolated frei0r filter");
  freej_edit::effect_parameters(effect_, *instance, {});

  input_.resize(std::size_t(width) * height);
  auto *bytes = reinterpret_cast<std::uint8_t *>(input_.data());
  for (unsigned y = 0; y < height; ++y) {
    const auto *row = pixels + std::size_t(y) * stride;
    for (unsigned x = 0; x < width; ++x, bytes += 4) {
      // The frei0r adapter expects straight BGRA bytes. Coverage filters use
      // opaque grayscale because some plugins (including IIRblur) copy alpha.
      if (tint) {
        bytes[0] = bytes[1] = bytes[2] = row[x] >> 24;
        bytes[3] = 255;
      } else {
        const auto pixel = premultiplied ? freej_pixels::unassociate(row[x]) : row[x];
        bytes[0] = pixel;
        bytes[1] = pixel >> 8;
        bytes[2] = pixel >> 16;
        bytes[3] = pixel >> 24;
      }
    }
  }

  const Frei0rFrame input{input_.data(), width, height};
  const auto *result = instance->process_frames_at(seconds, &input, 1);
  if (!result) throw std::runtime_error("isolated frei0r filter did not produce a frame");
  const auto *output = reinterpret_cast<const std::uint8_t *>(result);
  for (unsigned y = 0; y < height; ++y) {
    auto *row = pixels + std::size_t(y) * stride;
    for (unsigned x = 0; x < width; ++x, output += 4) {
      const auto pixel = tint
        ? (*tint >> 8) | (std::uint32_t((output[2] * (*tint & 255) + 127) / 255) << 24)
        : std::uint32_t(output[3]) << 24 | std::uint32_t(output[2]) << 16 |
          std::uint32_t(output[1]) << 8 | output[0];
      const auto alpha = static_cast<std::uint32_t>((pixel >> 24) * opacity + 0.5);
      const auto straight = alpha ? (pixel & 0x00ffffff) | (alpha << 24) : 0;
      row[x] = premultiplied ? freej_pixels::associate(straight) : straight;
    }
  }
}
