#include "limiter.h"
#include <algorithm>
#include <cmath>
extern "C" {
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
}

namespace freej_edit {
namespace {
constexpr char options[] = "limit=0.79:level=false:latency=true:attack=5:release=50:asc=false";
constexpr int block_size = 4096;

void check(int result) {
  if (result >= 0) return;
  char reason[AV_ERROR_MAX_STRING_SIZE];
  av_strerror(result, reason, sizeof(reason));
  throw Error("unavailable_capability", "/audio/limiter", reason);
}
}

struct DialogueLimiter::Graph {
  AVFilterGraph *graph = avfilter_graph_alloc();
  AVFrame *frame = av_frame_alloc();
  AVFilterContext *source = nullptr, *sink = nullptr;
  std::vector<float> tail;
  ~Graph() { av_frame_free(&frame); avfilter_graph_free(&graph); }

  AVFilterContext *add(const char *name, const char *args) {
    auto *filter = avfilter_get_by_name(name);
    if (!filter) throw Error("unavailable_capability", "/audio/limiter", name);
    AVFilterContext *context = nullptr;
    check(avfilter_graph_create_filter(&context, filter, name, args, nullptr, graph));
    return context;
  }
};

DialogueLimiter::~DialogueLimiter() = default;

DialogueLimiter::DialogueLimiter(int rate, int channels, std::int64_t first)
    : graph_(std::make_unique<Graph>()), rate_(rate), channels_(channels), input_(first), output_(first) {
  auto &g = *graph_;
  if (!g.graph || !g.frame) throw std::bad_alloc();
  g.graph->nb_threads = 1;
  AVChannelLayout layout{};
  av_channel_layout_default(&layout, channels);
  char description[128];
  const int result = av_channel_layout_describe(&layout, description, sizeof(description));
  av_channel_layout_uninit(&layout);
  check(result);
  auto hz = std::to_string(rate);
  auto args = "time_base=1/" + hz + ":sample_rate=" + hz + ":sample_fmt=dbl:channel_layout=" + description;
  g.source = g.add("abuffer", args.c_str());
  auto *limiter = g.add("alimiter", options);
  g.sink = g.add("abuffersink", nullptr);
  check(avfilter_link(g.source, 0, limiter, 0));
  check(avfilter_link(limiter, 0, g.sink, 0));
  check(avfilter_graph_config(g.graph, nullptr));
}

std::int64_t DialogueLimiter::seek_start(std::int64_t first, std::int64_t clip_first,
                                         int rate, int channels, double gain, const Read &source) {
  // With auto-release off, a full release plus the look-ahead delay below the
  // ceiling returns every channel to unity. If no such run exists, use the trim.
  const int reset_samples = (rate * 55 + 999) / 1000 + 2;
  int quiet = 0;
  std::vector<float> pcm(block_size * channels);
  for (auto end = first; end > clip_first;) {
    auto begin = std::max(clip_first, end - block_size);
    std::fill(pcm.begin(), pcm.end(), 0.f);
    source(begin, end, pcm.data());
    for (auto i = end - begin; i-- > 0;) {
      const auto *frame = pcm.data() + i * channels;
      bool below = std::all_of(frame, frame + channels, [gain](float x) { return std::abs(x * gain) <= 0.79; });
      quiet = below ? quiet + 1 : 0;
      if (quiet >= reset_samples) return begin + i;
    }
    end = begin;
  }
  return clip_first;
}

void DialogueLimiter::read(std::int64_t first, std::int64_t end, std::int64_t clip_end,
                           double gain, const Read &source, float *destination) {
  auto &g = *graph_;
  if (!g.tail.empty()) {
    // At EOF the filter emits the whole look-ahead tail in one frame.
    auto count = static_cast<std::size_t>((end - first) * channels_);
    if (first != output_ || count > g.tail.size())
      throw Error("unavailable_capability", "/audio/limiter", "noncontiguous EOF drain");
    std::copy_n(g.tail.begin(), count, destination);
    g.tail.erase(g.tail.begin(), g.tail.begin() + count);
    output_ = end;
    return;
  }
  const int delay = rate_ * 5 / 1000 - 1;
  const auto input_end = end + std::min<std::int64_t>(delay, clip_end - end);
  std::vector<float> raw(block_size * channels_);
  auto drain = [&](int expected_status) {
    int status;
    while ((status = av_buffersink_get_frame(g.sink, g.frame)) >= 0) {
      auto *frame = g.frame;
      if (frame->format != AV_SAMPLE_FMT_DBL || frame->ch_layout.nb_channels != channels_)
        throw Error("unavailable_capability", "/audio/limiter", "unexpected limiter sample format");
      const auto *pcm = reinterpret_cast<const double *>(frame->data[0]);
      const auto from = std::max(first, output_), to = std::min(end, output_ + frame->nb_samples);
      if (from < to)
        std::copy_n(pcm + (from - output_) * channels_, (to - from) * channels_,
                    destination + (from - first) * channels_);
      if (output_ + frame->nb_samples > end) {
        auto after = std::max(end, output_) - output_;
        g.tail.insert(g.tail.end(), pcm + after * channels_, pcm + frame->nb_samples * channels_);
      }
      output_ += frame->nb_samples;
      av_frame_unref(frame);
    }
    if (status != expected_status) check(status);
  };
  while (input_ < input_end) {
    const auto count = int(std::min<std::int64_t>(block_size, input_end - input_));
    std::fill_n(raw.begin(), count * channels_, 0.f);
    source(input_, input_ + count, raw.data());
    auto *frame = g.frame;
    frame->format = AV_SAMPLE_FMT_DBL;
    frame->sample_rate = rate_;
    av_channel_layout_default(&frame->ch_layout, channels_);
    frame->pts = input_;
    frame->nb_samples = count;
    check(av_frame_get_buffer(frame, 0));
    auto *pcm = reinterpret_cast<double *>(frame->data[0]);
    std::transform(raw.begin(), raw.begin() + count * channels_, pcm, [gain](float x) { return x * gain; });
    check(av_buffersrc_add_frame(g.source, frame));
    input_ += count;
    drain(AVERROR(EAGAIN));
  }
  // Compensate look-ahead through the exclusive trim end.
  if (input_ == clip_end && output_ < end) {
    check(av_buffersrc_close(g.source, input_, 0));
    drain(AVERROR_EOF);
  }
  if (output_ < end || output_ > clip_end)
    throw Error("unavailable_capability", "/audio/limiter", "incomplete compensated sample span");
  output_ = end;
}

Json limiter_capability() {
  constexpr int length = 512;
  bool available = false;
  try {
    DialogueLimiter limiter(48000, 2, 0);
    std::vector<float> pcm(2 * length);
    limiter.read(0, length, length, 1, [](auto first, auto end, float *out) {
      if (end == length) {
        out[2 * (end - first) - 2] = 2;
        out[2 * (end - first) - 1] = -1;
      }
    }, pcm.data());
    available = std::all_of(pcm.begin(), pcm.end() - 2, [](float v) { return v == 0; }) &&
                std::abs(pcm[2 * length - 2] - .79) < 1e-6 && std::abs(pcm.back() + .395) < 1e-6;
  } catch (const Error &) {}
  return Json::Object{{"available", available}, {"filter", "alimiter"}, {"options", options},
                      {"libavfilter_version", static_cast<std::int64_t>(avfilter_version())}};
}
}
