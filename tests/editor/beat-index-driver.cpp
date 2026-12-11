#include "editor/analysis.h"
#include <iostream>

int main(int argc,char **argv) {
  try {
    if (argc!=3) return 2;
    const auto project=freej_edit::load_project(argv[1]);
    const auto index=freej_edit::index_recorded_beats(project,"pre:music",argv[2]);
    if (index.events.empty() || !std::get<bool>(index.cache.at("hit").value)) return 1;
    // Query in reverse, exactly on each event, then half a sample before it.
    for (auto i=index.events.size();i>0;--i) {
      auto beat=index.events[i-1].sample;
      freej_edit::Rational at(beat,index.rate),before(2*beat-1,2*index.rate);
      if (index.after(at)!=i || index.after(before)!=i-1 || index.after(at)!=i) return 1;
    }
    std::cout<<"checked "<<index.events.size()<<" beats at exact and fractional sample times\n";
    return 0;
  } catch (const std::exception &error) { std::cerr<<error.what()<<'\n'; return 1; }
}
