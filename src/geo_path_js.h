#pragma once

#include <callbacks_js.h>
#include <geo_path.h>

namespace freej_path_js {

bool array_length(JSContext *cx, JS::HandleValue value, uint32_t &length);
bool dense_element(JSContext *cx, JS::HandleObject array, uint32_t index, JS::MutableHandleValue value);

struct Stroke {
  const GeoPath *path;
  double end = 1.0;
  GeoPath::Point offset{};
  std::optional<uint32_t> ink;
};

JS(create);
bool read_stroke(JSContext *cx, unsigned argc, const JS::HandleValueArray &argv, Stroke &stroke);

} // namespace freej_path_js
