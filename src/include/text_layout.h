#ifndef FREEJ_TEXT_LAYOUT_H
#define FREEJ_TEXT_LAYOUT_H
#include <cstdint>
#include <string>
#include <vector>
namespace freej_text {
struct Raster {
  int width=0,height=0;
  std::vector<std::uint8_t> alpha;
};
// Immutable caller-owned font bytes, alive through this call; no path reopen.
Raster raster(const std::vector<std::uint8_t> &font_bytes,int size,const std::string &text,int wrap,const std::string &align);
}
#endif
