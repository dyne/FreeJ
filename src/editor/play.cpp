#include "play.h"
#include "render.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <chrono>
#include <climits>
#include <cstdio>
#include <deque>
#include <iostream>
#include <optional>

namespace freej_edit {
namespace {
using namespace freej_engine;
using Clock = std::chrono::steady_clock;

Rational parse_time(const std::string &text) {
  if (text.size()!=8 || text[2]!=':' || text[5]!=':' ||
      text.find_first_not_of("0123456789:")!=std::string::npos ||
      text.find(':',6)!=std::string::npos || std::count(text.begin(),text.end(),':')!=2 ||
      text[3]>'5' || text[6]>'5')
    throw Error("invalid_request","/time","expected HH:MM:SS");
  return Rational(std::stoi(text.substr(0,2))*3600+std::stoi(text.substr(3,2))*60+std::stoi(text.substr(6)));
}

std::string timecode(Rational t) {
  auto ms=t*Rational(1000);
  long long value=ms.num/ms.den;
  char out[48];
  std::snprintf(out,sizeof(out),"%s%02lld:%02lld:%02lld.%03lld",value<0?"-":"",
      std::abs(value/3600000),std::abs(value/60000)%60,std::abs(value/1000)%60,std::abs(value%1000));
  return out;
}

void check(bool ok,const char *operation) {
  if (!ok) throw Error("playback_error","/play",std::string(operation)+": "+SDL_GetError());
}

template<typename T,void (*destroy)(T *)>
using Handle=std::unique_ptr<T,decltype(destroy)>;

struct Devices {
  Handle<SDL_Window,SDL_DestroyWindow> window{nullptr,SDL_DestroyWindow};
  Handle<SDL_Renderer,SDL_DestroyRenderer> renderer{nullptr,SDL_DestroyRenderer};
  Handle<SDL_Texture,SDL_DestroyTexture> texture{nullptr,SDL_DestroyTexture};
  Handle<SDL_AudioStream,SDL_DestroyAudioStream> audio{nullptr,SDL_DestroyAudioStream};
  std::string sequence_line,source_line;
  const std::string name_line;
  const int width,height;
  static constexpr int footer=40;

  explicit Devices(const Project &p)
    :name_line(std::get<std::string>(p.document.at("id").value)),width(p.width),height(p.height) {
    SDL_Rect desktop{};
    check(SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(),&desktop),"get desktop dimensions");
    const double scale=std::min({1.,desktop.w*0.9/p.width,(desktop.h*0.9-footer)/p.height});
    window.reset(SDL_CreateWindow("FreeJ",std::max(190,int(p.width*scale)),
                                  std::max(1,int(p.height*scale))+footer,SDL_WINDOW_RESIZABLE));
    check(bool(window),"open review window");
    renderer.reset(SDL_CreateRenderer(window.get(),nullptr));
    check(bool(renderer),"create renderer");
    texture.reset(SDL_CreateTexture(renderer.get(),SDL_PIXELFORMAT_ARGB8888,SDL_TEXTUREACCESS_STREAMING,p.width,p.height));
    check(bool(texture),"create preview texture");
    if (p.audio_channels) {
      SDL_AudioSpec spec{SDL_AUDIO_F32,p.audio_channels,p.sample_rate};
      audio.reset(SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,&spec,nullptr,nullptr));
      check(bool(audio),"open audio playback device");
    }
  }
  void show(const Frame &picture,const std::string &label,std::string sequence,std::string source) {
    sequence_line=std::move(sequence);
    source_line=std::move(source);
    check(SDL_UpdateTexture(texture.get(),nullptr,picture.pixels.data(),picture.layout.stride_bytes),"upload composite");
    redraw();
    check(SDL_SetWindowTitle(window.get(),label.c_str()),"set review timecode");
  }
  void redraw() {
    auto *r=renderer.get();
    int w,h;
    check(SDL_GetRenderOutputSize(r,&w,&h),"read window size");
    float area=std::max(1,h-footer);
    float scale=std::min(float(w)/width,area/height);
    SDL_FRect image{(w-width*scale)/2,(area-height*scale)/2,width*scale,height*scale};
    check(SDL_SetRenderDrawColor(r,0,0,0,255) && SDL_RenderClear(r) && SDL_RenderTexture(r,texture.get(),nullptr,&image)
          && SDL_SetRenderDrawColor(r,255,255,255,255)
          && SDL_RenderDebugText(r,5,area+3,name_line.c_str())
          && SDL_RenderDebugText(r,5,area+15,sequence_line.c_str())
          && SDL_RenderDebugText(r,5,area+27,source_line.c_str())
          && SDL_RenderPresent(r),"present composite");
  }
};

class Player {
public:
  Player(const Project &p,Devices &devices,std::optional<std::int64_t> stop,bool timings)
    : p_(p),devices_(devices),clock_({project_source(p)},{{unsigned(p.width),unsigned(p.height),{0}}},
        options(p)),stop_(stop),timings_(timings) {}

  void run(std::int64_t start,Clock::time_point opened,Clock::time_point loaded) {
    auto ready=Clock::now();
    locate(start,false);
    if (timings_) {
      auto shown=Clock::now();
      std::cerr<<"first_picture_ms="<<ms(opened,shown)<<" load_project_ms="<<ms(opened,loaded)
               <<" setup_ms="<<ms(loaded,ready)<<" first_tick_and_present_ms="<<ms(ready,shown)<<'\n';
    }
    for (;;) {
      SDL_Event event;
      if (SDL_WaitEventTimeout(&event,paused_ ? 100 : 2)) {
        do {
          if (event.type==SDL_EVENT_QUIT || event.type==SDL_EVENT_WINDOW_CLOSE_REQUESTED) return;
          if (event.type==SDL_EVENT_WINDOW_EXPOSED || event.type==SDL_EVENT_WINDOW_RESIZED) devices_.redraw();
          if (event.type!=SDL_EVENT_KEY_DOWN || event.key.repeat) continue;
          switch (event.key.key) {
            case SDLK_ESCAPE: case SDLK_Q: return;
            case SDLK_SPACE:
              if (paused_) locate(ended_ ? 0 : current_->request.frame,false);
              else {
                reset_audio();
                pending_.clear();
                paused_=true;
                display();
              }
              break;
            case SDLK_LEFT: {
              auto began=Clock::now();
              locate(frame_at(std::max(Rational(),current_->request.begin-Rational(5))),paused_);
              if (timings_) std::cerr<<"backward_seek_ms="<<ms(began,Clock::now())<<'\n';
              break;
            }
            case SDLK_RIGHT:
              if (paused_) locate(std::min(current_->request.frame+1,p_.output_count()-1),true);
              break;
          }
        } while (SDL_PollEvent(&event));
      }
      if (!paused_) advance();
    }
  }

private:
  static CompositionOptions options(const Project &p) {
    CompositionOptions o;
    o.request_at=[&p](auto n,const auto &r){return p.request(n,r.epoch);};
    return o;
  }
  static double ms(Clock::time_point a,Clock::time_point b) {
    return std::chrono::duration<double,std::milli>(b-a).count();
  }
  std::int64_t frame_at(Rational time) const {
    auto scaled=time*p_.cadence;
    return scaled.num/scaled.den;
  }
  void display() {
    const auto t=current_->request.begin;
    std::string label=std::get<std::string>(p_.document.at("id").value)+" | Sequence "+timecode(t);
    // Clip order is compositor order. The uppermost active video is the review reference.
    auto clip=std::find_if(p_.clips.rbegin(),p_.clips.rend(),[&](const auto &c) {
      return c.kind=="video" && c.active_at(t);
    });
    std::string source="--";
    if (clip!=p_.clips.rend()) {
      source=timecode(clip->source_time(t));
      label+=" | "+clip->id+" source "+source;
    }
    else label+=" | No video clip";
    if (paused_) label+=ended_ ? " | End" : " | Paused";
    devices_.show(*current_->views.front(),label,"Sequence "+timecode(t),"Source   "+source);
    if (timings_ && paused_) std::cerr<<label<<'\n';
  }
  void reset_audio() {
    auto *audio=devices_.audio.get();
    if (audio) check(SDL_PauseAudioStreamDevice(audio) && SDL_ClearAudioStream(audio),"reset audio playhead");
  }
  void locate(std::int64_t frame,bool pause) {
    reset_audio();
    pending_.clear();
    ended_=false;
    if (stop_ && frame==*stop_) { pause=true; stop_.reset(); }
    paused_=pause;
    current_=clock_.evaluate(p_.request(frame,++epoch_));
    next_=frame+1;
    origin_=current_->request.first_sample;
    submitted_=origin_;
    display();
    if (paused_) return;
    submit(*current_);
    anchored_=Clock::now();
    if (devices_.audio) check(SDL_ResumeAudioStreamDevice(devices_.audio.get()),"start audio playback");
  }
  void submit(const CompletedComposition &tick) {
    auto *audio=devices_.audio.get();
    if (audio) {
      const auto &pcm=tick.audio.samples;
      if (pcm.size()>INT_MAX/sizeof(float)) throw Error("playback_error","/audio","audio tick too large");
      check(SDL_PutAudioStreamData(audio,pcm.data(),int(pcm.size()*sizeof(float))),"queue timeline PCM");
      if (tick.request.frame+1==p_.output_count() || (stop_ && tick.request.frame+1==*stop_))
        check(SDL_FlushAudioStream(audio),"flush final audio samples");
    }
    submitted_=tick.request.end_sample;
  }
  std::int64_t played() const {
    if (auto *audio=devices_.audio.get()) {
      int bytes=SDL_GetAudioStreamQueued(audio);
      check(bytes>=0,"read playback clock");
      return submitted_-bytes/(p_.audio_channels*int(sizeof(float)));
    }
    return origin_+std::int64_t(std::chrono::duration<double>(Clock::now()-anchored_).count()*p_.sample_rate);
  }
  void advance() {
    auto sample=played();
    if (!pending_.empty() && pending_.front()->request.first_sample<=sample) {
      current_=std::move(pending_.front());
      pending_.pop_front();
      if (stop_ && current_->request.frame==*stop_) {
        stop_.reset();
        paused_=true;
      }
      display();
      if (paused_) return;
    }
    if (next_==p_.output_count() && pending_.empty() && sample>=current_->request.end_sample) {
      paused_=ended_=true;
      display();
      return;
    }
    // Bound lookahead in both time and frame leases. The device consumes each
    // sample once, even if presenting a frame takes longer than its interval.
    if (pending_.size()<3 && next_<p_.output_count() && (!stop_ || next_<=*stop_) &&
        submitted_-sample<=p_.sample_rate/8) {
      auto tick=clock_.evaluate(p_.request(next_++,epoch_));
      if (!stop_ || tick->request.frame!=*stop_) submit(*tick);
      pending_.push_back(std::move(tick));
    }
  }
  const Project &p_;
  Devices &devices_;
  CompositionClock clock_;
  CompositionLease current_;
  std::deque<CompositionLease> pending_;
  std::optional<std::int64_t> stop_;
  bool timings_,paused_=false,ended_=false;
  std::uint64_t epoch_=0;
  std::int64_t next_=0,origin_=0,submitted_=0;
  Clock::time_point anchored_;
};
}

void play_command(int argc,char **argv) {
  auto opened=Clock::now();
  if (argc<3) throw Error("invalid_request","/project","play requires a saved sequence");
  std::optional<Rational> start,stop;
  bool timings=false;
  for (int i=3;i<argc;++i) {
    std::string arg=argv[i];
    if (arg=="--start" && !start && i+1<argc) start=parse_time(argv[++i]);
    else if (arg=="--pause-at" && !stop && i+1<argc) stop=parse_time(argv[++i]);
    else if (arg=="--timings" && !timings) timings=true;
    else throw Error("invalid_request","/arguments","unknown, incomplete or repeated play option: "+arg);
  }
  auto p=load_project(argv[2]);
  auto loaded=Clock::now();
  if (!p.sequence) throw Error("invalid_request","/project","play requires a version-2 sequence");
  auto frame=[&](Rational t) {
    if (!(t<p.finish)) throw Error("invalid_request","/time","review time outside sequence");
    auto pos=t*p.cadence;
    return pos.num/pos.den;
  };
  auto begin=frame(start.value_or(Rational()));
  std::optional<std::int64_t> pause;
  if (stop) {
    if (*stop<start.value_or(Rational())) throw Error("invalid_request","/pause-at","pause precedes start");
    pause=frame(*stop);
  }
  auto flags=SDL_INIT_VIDEO|(p.audio_channels ? SDL_INIT_AUDIO : 0u);
  check(SDL_InitSubSystem(flags),"initialize preview devices");
  struct Quit { SDL_InitFlags flags; ~Quit(){SDL_QuitSubSystem(flags);} } quit{flags};
  Devices devices(p);
  Player(p,devices,pause,timings).run(begin,opened,loaded);
}
}
