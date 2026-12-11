#pragma once
#include "media.h"

namespace freej_edit {
struct RecordedBeatIndex;
enum class BeatFeature { pulse, phase, bpm };

struct BeatMapping {
  double gain, bias, minimum, maximum, attack, release;
};

struct BeatPoint { double raw, value; };

// Prepared once per mapping. A span is a step or ramp on the sequence clock;
// its initial envelope lets every lookup start at the requested interval.
class BeatControl {
public:
  BeatControl(const RecordedBeatIndex &index,BeatFeature feature,Rational pulse_duration,
              Rational finish,BeatMapping mapping);
  BeatPoint at(Rational time) const;
private:
  struct Span {
    Rational begin,end;
    double from,to,envelope;
  };
  BeatMapping mapping_;
  std::vector<Span> spans_;
  double envelope(const Span &span,double elapsed) const;
};
}
