#include "editor/mix.h"
#include "editor/render.h"
#include <algorithm>
#include <chrono>
#include <iostream>

namespace {
using namespace freej_edit;
using Clock=std::chrono::steady_clock;
double elapsed(Clock::time_point start) {
  return std::chrono::duration<double,std::milli>(Clock::now()-start).count();
}

void report(Json value) { std::cout<<value.dump()<<std::endl; }
void report(const Error &error) {
  report(Json::Object{{"code",error.code},{"field",error.field},{"message",error.message}});
}
}

int main(int argc,char **argv) {
  if (argc!=3) return 2;
  try {
    const auto start=Clock::now();
    const auto p=load_project(argv[1],ProjectLoadMode::read_only,MediaVerification::watched);
    auto request=p.request(std::stoll(argv[2]));
    for (std::string name;std::getline(std::cin,name);) {
      try {
        const auto began=Clock::now();
        const auto selected=std::find_if(p.layouts.begin(),p.layouts.end(),
            [&](const auto &candidate){return candidate.id==name;});
        if (selected==p.layouts.end()) return 2;
        const auto &layout=*selected;
        auto source=review_picture_source(p,layout);
        auto frame=source->prepare(request,source->resolve(request));
        AudioWindow audio(p);
        auto samples=audio.read("master",request.first_sample,request.end_sample);
        const auto picture_ms=elapsed(began);
        const auto loaded_and_composed_ms=elapsed(start);
        const auto verify=Clock::now();
        const auto identity=watched_identity(p,layout);
        const auto verify_ms=elapsed(verify);
        report(Json::Object{{"identity",identity},{"revision",p.document.at("revision")},{"layout",name},
            {"picture",digest_bytes(reinterpret_cast<const std::uint8_t *>(frame->pixels.data()),
                frame->pixels.size()*sizeof(frame->pixels.front()))},
            {"pcm",digest_pcm(samples.data(),samples.size())},
            {"prepare_ms",picture_ms},{"loaded_and_composed_ms",loaded_and_composed_ms},{"verify_ms",verify_ms}});
      } catch (const Error &error) { report(error); }
    }
    return 0;
  } catch (const Error &error) { report(error); }
  catch (const std::exception &error) { std::cerr<<error.what()<<'\n'; }
  return 1;
}
