#pragma once

#include "json.h"
#include <functional>
#include <memory>

namespace freej_edit {
Json limiter_capability();

// One channel-linked graph per trimmed clip, on the mixer's sample grid.
class DialogueLimiter {
public:
  using Read = std::function<void(std::int64_t, std::int64_t, float *)>;
  DialogueLimiter(int rate, int channels, std::int64_t first);
  ~DialogueLimiter();
  DialogueLimiter(const DialogueLimiter &) = delete;
  DialogueLimiter &operator=(const DialogueLimiter &) = delete;
  std::int64_t output_position() const { return output_; }
  void read(std::int64_t first, std::int64_t end, std::int64_t clip_end,
            double gain, const Read &source, float *destination);
  static std::int64_t seek_start(std::int64_t first, std::int64_t clip_first,
                                 int rate, int channels, double gain, const Read &source);
private:
  struct Graph;
  std::unique_ptr<Graph> graph_;
  int rate_, channels_;
  std::int64_t input_, output_;
};
}
