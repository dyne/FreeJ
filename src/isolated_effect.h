#pragma once

#include <cstdint>
#include <optional>
#include "editor/project.h"

// Shared by temporary drawing targets. The caller owns the pixels, in native
// packed ARGB, and selects their alpha association. The plugin sees BGRA bytes.
class IsolatedEffect {
public:
  static constexpr unsigned max_dimension = 2048;
  static unsigned padded_size(unsigned size, unsigned padding);

  void configure(const std::string &plugin, const freej_edit::Json &controls);
  void apply(std::uint32_t *pixels, std::size_t stride, unsigned width, unsigned height,
             double seconds, double opacity, std::optional<std::uint32_t> tint,
             bool premultiplied);
private:
  freej_edit::Effect effect_;
  std::vector<std::uint32_t> input_;
};
