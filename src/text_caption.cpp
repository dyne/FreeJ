#include "text_caption.h"
#ifdef WITH_TEXTLAYER

#include "isolated_effect.h"
#include "rgba_pixels.h"
#include "sdl_pixels.h"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace freej_text {
namespace {

using freej_edit::Json;
using Pixel = std::uint32_t;
using Surface = std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)>;
constexpr std::size_t pixel_limit = 8 * 1024 * 1024;
constexpr int dimension_limit = 4096;

[[noreturn]] void invalid(const std::string &message) {
  throw std::runtime_error("TextLayer caption " + message);
}

void fields(const Json &value, std::initializer_list<std::string_view> names) {
  const auto *object = std::get_if<Json::Object>(&value.value);
  if (!object) invalid("expects an options object");
  for (const auto &[name, unused] : *object)
    if (std::find(names.begin(), names.end(), name) == names.end())
      invalid("has an unknown field: " + name);
}

double number(const Json &value, const char *field, double low, double high) {
  double n;
  if (const auto *integer = std::get_if<std::int64_t>(&value.value)) n = *integer;
  else if (const auto *real = std::get_if<double>(&value.value)) n = *real;
  else invalid(std::string("expects a number for ") + field);
  if (!std::isfinite(n) || n < low || n > high)
    invalid(std::string("has an out-of-range ") + field);
  return n;
}

double setting(const Json &object, const char *field, double fallback, double low, double high) {
  return object.has(field) ? number(object.at(field), field, low, high) : fallback;
}

int integer(const Json &object, const char *field, int fallback, int low, int high) {
  const double n = setting(object, field, fallback, low, high);
  if (n != std::trunc(n)) invalid(std::string("expects an integer for ") + field);
  return static_cast<int>(n);
}

std::string text(const Json &value, const char *field) {
  const auto *str = std::get_if<std::string>(&value.value);
  if (!str || str->empty() || str->find('\0') != std::string::npos)
    invalid(std::string("expects a nonempty string for ") + field);
  return *str;
}

Pixel rgba(const Json &value, const char *field) {
  const double n = number(value, field, 0, 0xffffffffu);
  if (n != std::trunc(n)) invalid(std::string("expects a packed RGBA integer for ") + field);
  return static_cast<Pixel>(n);
}

Pixel ink(const Json &object, const char *field, Pixel fallback) {
  if (!object.has(field)) return fallback;
  const auto packed = rgba(object.at(field), field);
  return (packed >> 8) | (packed << 24);
}

struct Mask {
  int width = 0, height = 0;
  std::vector<std::uint8_t> alpha;
};

Mask glyph_mask(TTF_Font *font, const std::string &word, std::size_t &remaining) {
  int measured_width = 0, measured_height = 0;
  if (!TTF_GetStringSize(font, word.data(), word.size(), &measured_width, &measured_height))
    invalid(SDL_GetError());
  if (measured_width > dimension_limit || measured_height > dimension_limit ||
      std::size_t(measured_width) * measured_height > remaining)
    invalid("glyph raster exceeds its size limit");

  Surface source(TTF_RenderText_Blended(font, word.data(), word.size(), {255,255,255,255}), SDL_DestroySurface);
  if (!source) invalid(SDL_GetError());
  const int width = source->w, height = source->h;
  const auto count = std::size_t(width) * height;
  if (!width || !height || width > dimension_limit || height > dimension_limit || count > remaining)
    invalid("glyph raster exceeds its size limit");

  Surface pixels(SDL_ConvertSurface(source.get(), SDL_PIXELFORMAT_RGBA32), SDL_DestroySurface);
  if (!pixels) invalid(SDL_GetError());

  Mask out{width, height, std::vector<std::uint8_t>(count)};
  const auto *bytes = static_cast<const std::uint8_t *>(pixels->pixels);
  for (int y = 0; y < height; ++y) {
    const auto *row = bytes + std::size_t(y) * pixels->pitch;
    for (int x = 0; x < width; ++x)
      out.alpha[std::size_t(y) * width + x] = row[x * 4 + 3];
  }
  remaining -= count;
  return out;
}

struct Plane {
  Pixel *pixels;
  int width, height, stride;

  void put(int x, int y, Pixel color) const {
    if (x >= 0 && x < width && y >= 0 && y < height)
      freej_pixels::straight_over(pixels[std::size_t(y) * stride + x], color);
  }
};

Pixel coverage(Pixel color, unsigned alpha) {
  return (color & 0x00ffffff) | (((color >> 24) * alpha + 127) / 255 << 24);
}

void paint_mask(Plane dst, const Mask &mask, int x, int y, double scale, Pixel color) {
  if (!(color >> 24) || mask.alpha.empty()) return;
  const int width = std::lround(mask.width * scale), height = std::lround(mask.height * scale);
  for (int j = 0; j < height; ++j) {
    const double sy = std::clamp((j + 0.5) / scale - 0.5, 0.0, double(mask.height - 1));
    const auto row = std::size_t(sy) * mask.width;
    const auto next = std::size_t(std::min(int(sy) + 1, mask.height - 1)) * mask.width;
    for (int i = 0; i < width; ++i) {
      unsigned a;
      if (scale == 1) {
        a = mask.alpha[row + i];
      } else {
        const double sx = std::clamp((i + 0.5) / scale - 0.5, 0.0, double(mask.width - 1));
        const int lo = sx, hi = std::min(lo + 1, mask.width - 1);
        const double upper = std::lerp(mask.alpha[row + lo], mask.alpha[row + hi], sx - lo);
        const double lower = std::lerp(mask.alpha[next + lo], mask.alpha[next + hi], sx - lo);
        a = std::lround(std::lerp(upper, lower, sy - int(sy)));
      }
      if (a) dst.put(x + i, y + j, coverage(color, a));
    }
  }
}

void badge(Plane dst, int x, int y, int width, int height, int radius, Pixel color) {
  if (!(color >> 24)) return;
  radius = std::min({radius, width / 2, height / 2});
  for (int j = 0; j < height; ++j) {
    const int dy = std::max({radius - j - 1, j - (height - radius), 0});
    for (int i = 0; i < width; ++i) {
      const int dx = std::max({radius - i - 1, i - (width - radius), 0});
      if (dx * dx + dy * dy <= radius * radius) dst.put(x + i, y + j, color);
    }
  }
}

struct Word {
  double begin, end;
  bool new_line = false;
  Mask body, outline;
  int x = 0, y = 0, slot = 0;
};

} // namespace

double caption_time(const Json &value) {
  constexpr double max_seconds = 86400;
  if (!std::holds_alternative<Json::Object>(value.value))
    return number(value, "time in seconds", 0, max_seconds);
  fields(value, {"num", "den"});
  const double num = number(value.at("num"), "num", 0, 9007199254740991.);
  const double den = number(value.at("den"), "den", 1, 9007199254740991.);
  if (std::trunc(num) != num || std::trunc(den) != den || num / den > max_seconds)
    invalid("expects a bounded rational time");
  return num / den;
}

struct Caption::Layout {
  std::vector<Word> words;
  int width, height = 0, outline, padding, radius, underline_height, margin;
  Pixel normal, active, background, underline, outline_ink;
  std::optional<Pixel> spoken;
  double pop, duration;
  std::unique_ptr<IsolatedEffect> effect;
  std::optional<Pixel> effect_tint;
  bool replace_ink = false;
  double gain = 1;
  int effect_padding = 16;
  std::vector<Pixel> scratch;

  struct Frame {
    int word;
    int spoken;
    bool visible;
    double zoom, effect_time;
    bool operator==(const Frame &) const = default;
  };
  std::optional<Frame> last;

  Layout(TTF_Font *font, SDL_Color color, const Json &cues, const Json &style);
  Frame at(double seconds) const;
  void paint_word(Plane image, const Word &word, double zoom, Pixel color, bool highlight, bool body = true);
  void paint_effect(Plane image, const Word &word, int x, int y, double zoom, Pixel color, double seconds);
};

Caption::Layout::Layout(TTF_Font *selected, SDL_Color color, const Json &cues, const Json &style) {
  if (!selected) invalid("requires an open font");
  fields(style, {"width", "align", "direction", "color", "spokenColor", "outline", "outlineColor", "gap", "lineGap", "highlight"});
  const auto highlight = style.has("highlight") ? style.at("highlight") : Json::Object{};
  fields(highlight, {"color", "background", "padding", "radius", "underline", "underlineWidth", "scale", "duration", "effect"});
  width = integer(style, "width", 0, 0, dimension_limit);
  const auto align = style.has("align") ? text(style.at("align"), "align") : "center";
  if (align != "left" && align != "center" && align != "right") invalid("alignment must be left, center, or right");
  const auto direction = style.has("direction") ? text(style.at("direction"), "direction") : "ltr";
  if (direction != "ltr" && direction != "rtl") invalid("direction must be ltr or rtl");

  normal = ink(style, "color", Pixel(SDL_ALPHA_OPAQUE) << 24u | Pixel(color.r) << 16 | Pixel(color.g) << 8 | color.b);
  outline_ink = ink(style, "outlineColor", 0xff000000);
  outline = integer(style, "outline", 2, 0, 16);
  if (style.has("spokenColor")) spoken = ink(style, "spokenColor", normal);
  active = ink(highlight, "color", 0xffffdf43);
  background = ink(highlight, "background", 0);
  underline = ink(highlight, "underline", 0);
  padding = integer(highlight, "padding", 5, 0, 64);
  radius = integer(highlight, "radius", 10, 0, 128);
  underline_height = integer(highlight, "underlineWidth", 3, 1, 32);
  pop = setting(highlight, "scale", 1.12, 1, 2);
  duration = setting(highlight, "duration", 0.18, 0.01, 2);

  margin = 1;
  if (highlight.has("effect")) {
    const auto &options = highlight.at("effect");
    fields(options, {"plugin", "controls", "tint", "opacity", "padding", "placement"});
    const auto plugin = text(options.at("plugin"), "plugin");
    if (options.has("placement")) {
      const auto placement = text(options.at("placement"), "effect placement");
      if (placement != "behind" && placement != "replace")
        invalid("effect placement must be behind or replace");
      replace_ink = placement == "replace";
    }
    gain = setting(options, "opacity", 1, 0, 1);
    effect_padding = integer(options, "padding", 16, 0, 128);
    if (options.has("tint")) effect_tint = rgba(options.at("tint"), "tint");
    effect = std::make_unique<IsolatedEffect>();
    effect->configure(plugin, options.has("controls") ? options.at("controls") : Json::Object{});
    margin = effect_padding + 7;
  }

  const auto *list = std::get_if<Json::Array>(&cues.value);
  if (!list || list->empty() || list->size() > 128) invalid("expects 1 to 128 timed words");
  std::unique_ptr<TTF_Font, decltype(&TTF_CloseFont)> font(TTF_CopyFont(selected), TTF_CloseFont);
  if (!font || !TTF_SetFontOutline(font.get(), 0)) invalid(SDL_GetError());
  if (direction == "rtl") {
    int major = 0;
    TTF_GetHarfBuzzVersion(&major, nullptr, nullptr);
    if (!major) invalid("right-to-left shaping requires HarfBuzz in SDL_ttf");
    if (!TTF_SetFontDirection(font.get(), TTF_DIRECTION_RTL)) invalid(SDL_GetError());
  }

  int space = 0, unused = 0;
  if (!TTF_GetStringSize(font.get(), " ", 1, &space, &unused)) invalid(SDL_GetError());
  const int gap = integer(style, "gap", space, 0, 128);
  const int line_gap = integer(style, "lineGap", 0, 0, 128);
  const int inset = (background >> 24) || (underline >> 24) ? padding : 0;
  std::size_t remaining = pixel_limit;
  int row_height = 0;
  double previous_end = 0;
  for (const auto &cue : *list) {
    fields(cue, {"text", "begin", "end", "breakBefore"});
    Word word{caption_time(cue.at("begin")), caption_time(cue.at("end"))};
    if (word.begin < previous_end || word.end <= word.begin)
      invalid("word intervals must be ordered, positive, and nonoverlapping");
    previous_end = word.end;
    if (cue.has("breakBefore")) {
      const auto *flag = std::get_if<bool>(&cue.at("breakBefore").value);
      if (!flag) invalid("expects a Boolean for breakBefore");
      word.new_line = *flag;
    }
    const auto label = text(cue.at("text"), "word text");
    if (label.size() > 512 || label.find_first_of("\r\n\t") != std::string::npos ||
        label.find_first_not_of(' ') == std::string::npos)
      invalid("expects a single-line word or phrase of at most 512 UTF-8 bytes");
    if (!TTF_SetFontOutline(font.get(), 0)) invalid(SDL_GetError());
    word.body = glyph_mask(font.get(), label, remaining);
    if (outline) {
      if (!TTF_SetFontOutline(font.get(), outline)) invalid(SDL_GetError());
      word.outline = glyph_mask(font.get(), label, remaining);
    }
    const int widest = std::max(word.body.width, word.outline.width);
    const int tallest = std::max(word.body.height, word.outline.height);
    word.slot = std::ceil((widest + 2 * inset) * pop);
    row_height = std::max(row_height, int(std::ceil((tallest + 2 * inset) * pop)) +
                                         ((underline >> 24) ? underline_height : 0));
    if (effect && (IsolatedEffect::padded_size(std::ceil(word.body.width * pop), effect_padding) > IsolatedEffect::max_dimension ||
                   IsolatedEffect::padded_size(std::ceil(word.body.height * pop), effect_padding) > IsolatedEffect::max_dimension))
      invalid("padded effect word exceeds the filter geometry");
    words.push_back(std::move(word));
  }

  struct Line { std::size_t start, end; int advance; };
  std::vector<Line> lines;
  const int available = (width ? width : dimension_limit) - 2 * margin;
  int advance = 0, widest = 0;
  std::size_t start = 0;
  for (std::size_t i = 0; i < words.size(); ++i) {
    const auto &word = words[i];
    if (word.slot > available) invalid("word exceeds the caption width");
    if (i > start && (word.new_line || advance + gap + word.slot > available)) {
      widest = std::max(widest, advance);
      lines.push_back({start, i, advance});
      advance = 0;
      start = i;
    }
    advance += (advance ? gap : 0) + word.slot;
  }
  lines.push_back({start, words.size(), advance});
  widest = std::max(widest, advance);
  if (!width) width = widest + 2 * margin;
  height = 2 * margin + int(lines.size()) * row_height + int(lines.size() - 1) * line_gap;
  if (height > dimension_limit || std::size_t(width) * height > pixel_limit)
    invalid("frame exceeds the caption size limit");

  for (std::size_t row = 0; row < lines.size(); ++row) {
    const auto &line = lines[row];
    const int extra = width - 2 * margin - line.advance;
    int x = margin + (align == "left" ? 0 : align == "right" ? extra : extra / 2);
    for (std::size_t i = line.start; i < line.end; ++i) {
      auto &word = words[direction == "rtl" ? line.end - 1 - (i - line.start) : i];
      word.x = x + word.slot / 2;
      word.y = margin + int(row) * (row_height + line_gap) + (row_height - ((underline >> 24) ? underline_height : 0)) / 2;
      x += word.slot + gap;
    }
  }
}

Caption::Layout::Frame Caption::Layout::at(double seconds) const {
  if (seconds < words.front().begin || seconds >= words.back().end)
    return {-1, 0, false, 1, 0};
  const auto found = std::upper_bound(words.begin(), words.end(), seconds,
      [](double time, const Word &word) { return time < word.end; });
  const int i = found - words.begin();
  const bool playing = seconds >= found->begin;
  double zoom = 1;
  if (playing && pop > 1) {
    const double phase = (seconds - found->begin) / std::min(duration, found->end - found->begin);
    if (phase < 1) zoom += (pop - 1) * std::sin(phase * std::numbers::pi_v<double>);
  }
  return {playing ? i : -1, spoken ? i : 0, true, zoom, playing && effect ? seconds : 0};
}

void Caption::Layout::paint_effect(Plane image, const Word &word, int x, int y,
                                   double zoom, Pixel color, double seconds) {
  const unsigned w = IsolatedEffect::padded_size(std::lround(word.body.width * zoom), effect_padding);
  const unsigned h = IsolatedEffect::padded_size(std::lround(word.body.height * zoom), effect_padding);
  scratch.assign(std::size_t(w) * h, 0);
  Plane group{scratch.data(), int(w), int(h), int(w)};
  paint_mask(group, word.body, effect_padding, effect_padding, zoom, color);
  effect->apply(group.pixels, group.stride, w, h, seconds, gain, effect_tint, false);
  for (unsigned j = 0; j < h; ++j)
    for (unsigned i = 0; i < w; ++i) {
      const auto pixel = scratch[std::size_t(j) * w + i];
      if (pixel >> 24) image.put(x + int(i) - effect_padding, y + int(j) - effect_padding, pixel);
    }
}

void Caption::Layout::paint_word(Plane image, const Word &word, double zoom, Pixel color, bool highlight, bool body) {
  const auto offset_x = [&](const Mask &mask) { return word.x - std::lround(mask.width * zoom) / 2; };
  const auto offset_y = [&](const Mask &mask) { return word.y - std::lround(mask.height * zoom) / 2; };
  if (highlight) {
    const auto &box = outline ? word.outline : word.body;
    const int inset = std::lround(padding * zoom);
    const int x = offset_x(box) - inset, y = offset_y(box) - inset;
    const int w = std::lround(box.width * zoom) + 2 * inset, h = std::lround(box.height * zoom) + 2 * inset;
    badge(image, x, y, w, h, radius, background);
    badge(image, x, y + h, w, underline_height, underline_height / 2, underline);
  }
  paint_mask(image, word.outline, offset_x(word.outline), offset_y(word.outline), zoom, outline_ink);
  if (body) paint_mask(image, word.body, offset_x(word.body), offset_y(word.body), zoom, color);
}

Caption::Caption(TTF_Font *font, SDL_Color ink, const Json &words, const Json &style)
  : layout_(std::make_unique<Layout>(font, ink, words, style)) {}
Caption::~Caption() = default;

std::pair<int, int> Caption::size() const { return {layout_->width, layout_->height}; }
void Caption::invalidate() { layout_->last.reset(); }

Caption::Sample Caption::sample(double seconds) {
  if (!std::isfinite(seconds) || seconds < 0 || seconds > 86400) invalid("has an out-of-range time");
  auto &layout = *layout_;
  const auto frame = layout.at(seconds);
  if (layout.last == frame) return {{}, frame.word};
  const auto [width, height] = size();
  std::shared_ptr<SDL_Surface> surface(SDL_CreateSurface(width, height, freej_pixel_format()), SDL_DestroySurface);
  if (!surface) invalid(SDL_GetError());
  SDL_memset(surface->pixels, 0, std::size_t(surface->pitch) * height);
  Plane image{static_cast<Pixel *>(surface->pixels), width, height, int(surface->pitch / sizeof(Pixel))};
  if (frame.visible) {
    const auto paint_effect = [&](const Word &word) {
      const int x = word.x - std::lround(word.body.width * frame.zoom) / 2;
      const int y = word.y - std::lround(word.body.height * frame.zoom) / 2;
      layout.paint_effect(image, word, x, y, frame.zoom, layout.active, frame.effect_time);
    };
    if (layout.effect && !layout.replace_ink && frame.word >= 0)
      paint_effect(layout.words[frame.word]);
    for (int i = 0; i < int(layout.words.size()); ++i) {
      const auto &word = layout.words[i];
      if (i == frame.word) {
        layout.paint_word(image, word, frame.zoom, layout.active, true, !layout.replace_ink);
        if (layout.replace_ink) paint_effect(word);
      } else
        layout.paint_word(image, word, 1, i < frame.spoken ? *layout.spoken : layout.normal, false);
    }
  }
  layout.last = frame;
  return {std::move(surface), frame.word};
}

} // namespace freej_text
#endif
