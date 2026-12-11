#pragma once
#include "analysis.h"
#include <beat_observation.h>

namespace freej_edit {
struct RecordedFileBeats {
  RecordedBeatIndex beats{};
  Rational origin;
  std::int64_t frames = 0;
  std::vector<BeatObservation> points;
};
RecordedFileBeats index_file_beats(const std::filesystem::path &path,int stream,
                                   BeatProcessor::Tempo tempo);
}
