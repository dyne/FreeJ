#include "editor/play_progress.h"
#include <chrono>
#include <cstdio>
#include <thread>
using namespace freej_edit;
int main() {
  PlayProgress progress("controlled work");
  {
    PlayProgress::Phase phase("trusted total","measured.mov");
    phase.work("bytes",1000);
    for (unsigned i=1;i<=1000;++i) {
      phase.update(i);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }
  {
    PlayProgress::Phase phase("unknown total","offset.mov");
    phase.work("frames",std::nullopt);
    phase.update(1,5762.0); phase.update(2,5762.2);
  }
  {
    PlayProgress::Phase phase("contradicted total","short.mov");
    phase.work("frames",3); phase.update(4,3.0);
  }
  {
    PlayProgress::Phase phase("unfinished total","short.mov");
    phase.work("frames",10); phase.update(2,3.0);
  }
  {
    PlayProgress::Phase phase("empty work","empty.bin");
    phase.work("bytes",0); phase.update(0);
  }
  progress.presented();
  std::puts("{\"ok\":true,\"cases\":5}");
}
