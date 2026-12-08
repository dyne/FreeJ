#include "editor/mix.h"
#include "editor/play_profile.h"
#include <algorithm>
#include <array>
#include <iostream>

int main(int argc,char **argv) {
  try {
    if (argc!=2) return 2;
    auto project=freej_edit::load_project(argv[1]);
    freej_edit::AudioMix oracle(project);
    freej_edit::AudioWindow window(project);
    const auto total=project.sample_at(project.finish);
    std::vector<std::string> taps{"master"};
    for (auto &clip:project.clips) if (clip.kind=="audio") taps.push_back("source:"+clip.id);
    for (auto &track:project.audio_tracks) {
      taps.push_back("pre:"+track.id);
      taps.push_back("post:"+track.id);
    }
    for (const auto &tap:taps) {
      const auto &expected=oracle.tap(tap);
      auto check=[&](std::int64_t first,std::int64_t end) {
        auto actual=window.read(tap,first,end);
        const auto channels=project.audio_channels;
        if (!std::equal(actual.begin(),actual.end(),expected.begin()+first*channels,expected.begin()+end*channels))
          throw std::runtime_error(tap+" disagrees with offline PCM at "+std::to_string(first));
      };
      constexpr std::array<int,5> sizes{1,177,4097,931,229};
      std::size_t step=0;
      {
        freej_edit::PlayProfile profile(tap=="master");
        for (std::int64_t first=0;first<total;) {
          const auto end=std::min(total,first+sizes[step++%sizes.size()]);
          check(first,end);
          first=end;
        }
        std::uint64_t available=0;
        for (const auto &clip:project.clips)
          for (const auto &frame:clip.audio_index.frames) available+=frame.samples;
        if (tap=="master" && (profile.audio_samples==0 || profile.audio_samples>available))
          throw std::runtime_error("linear playback re-decoded a source prefix");
      }
      for (auto start:{total/3,total-53,total/7,total/2}) check(start,std::min(total,start+2719));
      for (std::int64_t boundary=4096;boundary<total;boundary+=4096) {
        check(boundary-1,std::min(total,boundary+2));
        check(boundary,std::min(total,boundary+4097));
      }
      check(total-1,total); // one-sample final window, after backward seeks
      check(total,total);
    }
    struct Stop {};
    freej_edit::AudioWindow interrupted(project);
    try {
      interrupted.read("master",total/2,total/2+2719,[]{throw Stop{};});
      throw std::runtime_error("expected a cancelled window");
    } catch (Stop &) {}
    auto retried=interrupted.read("master",total/2,total/2+2719);
    const auto &master=oracle.tap("master");
    if (!std::equal(retried.begin(),retried.end(),master.begin()+total/2*project.audio_channels))
      throw std::runtime_error("retry retained a partial envelope");
    std::cout<<"checked "<<taps.size()<<" offline taps over "<<total<<" sample frames\n";
    return 0;
  } catch (const std::exception &error) { std::cerr<<error.what()<<'\n'; return 1; }
}
