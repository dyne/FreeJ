#include "play.h"
#include "play_profile.h"
#include "mix.h"
#include "render.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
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
  std::string name_line,sequence_line,source_line;
  const bool named,switchable;
  bool focused=false,hovered=false,pressed=false;
  int width=0,height=0;
  const int footer;
  SDL_FRect switch_button{};

  Devices(const Project &p,const SequenceLayout &layout)
    :named(!layout.id.empty()),switchable(p.layouts.size()>1),footer(named ? 72 : 40) {
    SDL_Rect desktop{};
    check(SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(),&desktop),"get desktop dimensions");
    const double scale=std::min({1.,desktop.w*0.9/layout.width,(desktop.h*0.9-footer)/layout.height});
    const int min_width=switchable ? 460 : named ? 240 : 190;
    window.reset(SDL_CreateWindow("FreeJ",std::max(min_width,int(layout.width*scale)),
                                  std::max(1,int(layout.height*scale))+footer,SDL_WINDOW_RESIZABLE));
    check(bool(window),"open review window");
    if (named) check(SDL_SetWindowMinimumSize(window.get(),min_width,footer+32),"set review window minimum size");
    renderer.reset(SDL_CreateRenderer(window.get(),nullptr));
    check(bool(renderer),"create renderer");
    if (p.audio_channels) {
      SDL_AudioSpec spec{SDL_AUDIO_F32,p.audio_channels,p.sample_rate};
      audio.reset(SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,&spec,nullptr,nullptr));
      check(bool(audio),"open audio playback device");
    }
  }
  void show(const Frame &picture,const std::string &label,const std::string &name,
      std::string sequence,std::string source) {
    name_line=name;
    sequence_line=std::move(sequence);
    source_line=std::move(source);
    if (width!=int(picture.layout.width) || height!=int(picture.layout.height)) {
      width=int(picture.layout.width);
      height=int(picture.layout.height);
      texture.reset(SDL_CreateTexture(renderer.get(),SDL_PIXELFORMAT_ARGB8888,SDL_TEXTUREACCESS_STREAMING,width,height));
      check(bool(texture),"create preview texture");
    }
    check(SDL_UpdateTexture(texture.get(),nullptr,picture.pixels.data(),picture.layout.stride_bytes),"upload composite");
    redraw();
    check(SDL_SetWindowTitle(window.get(),label.c_str()),"set review timecode");
  }
  void text(float x,float y,float scale,const std::string &value) {
    auto *r=renderer.get();
    check(SDL_SetRenderScale(r,scale,scale) && SDL_RenderDebugText(r,x/scale,y/scale,value.c_str())
        && SDL_SetRenderScale(r,1,1),"draw review text");
  }
  void draw_layout_footer(int w,float area) {
    auto *r=renderer.get();
    const SDL_FRect panel{0,area,float(w),float(footer)};
    check(SDL_SetRenderDrawColor(r,21,31,43,255) && SDL_RenderFillRect(r,&panel),"draw review footer");
    constexpr float button_width=194;
    switch_button={w-button_width-12,area+20,button_width,32};
    const auto columns=std::size_t(std::max(4.f,((switchable ? switch_button.x : w)-24)/12));
    const auto name=name_line.size()<=columns ? name_line : name_line.substr(0,columns-3)+"...";
    check(SDL_SetRenderDrawColor(r,242,246,251,255),"set review text color");
    text(12,area+9,1.5f,name);
    text(12,area+31,1.25f,sequence_line);
    text(12,area+50,1.25f,source_line);
    if (!switchable) return;
    const auto fill=pressed ? SDL_Color{58,87,98,255} : hovered ? SDL_Color{45,67,81,255} : SDL_Color{36,52,66,255};
    check(SDL_SetRenderDrawColor(r,fill.r,fill.g,fill.b,fill.a) && SDL_RenderFillRect(r,&switch_button),
        "draw layout switch");
    const auto border=focused ? SDL_Color{139,217,207,255} : SDL_Color{104,127,144,255};
    check(SDL_SetRenderDrawColor(r,border.r,border.g,border.b,border.a) && SDL_RenderRect(r,&switch_button),
        "draw layout switch border");
    if (focused) {
      const SDL_FRect focus{switch_button.x-3,switch_button.y-3,switch_button.w+6,switch_button.h+6};
      check(SDL_RenderRect(r,&focus),"draw keyboard focus");
    }
    check(SDL_SetRenderDrawColor(r,242,246,251,255),"set layout switch text color");
    text(switch_button.x+12,switch_button.y+11,1.25f,"Switch layout (L)");
  }
  bool hits_switch(SDL_Event event) const {
    if (!switchable) return false;
    check(SDL_ConvertEventToRenderCoordinates(renderer.get(),&event),"read layout switch pointer");
    const SDL_FPoint point=event.type==SDL_EVENT_MOUSE_MOTION ? SDL_FPoint{event.motion.x,event.motion.y} :
        SDL_FPoint{event.button.x,event.button.y};
    return SDL_PointInRectFloat(&point,&switch_button);
  }
  void redraw() {
    if (!texture) return;
    auto *r=renderer.get();
    int w,h;
    check(SDL_GetRenderOutputSize(r,&w,&h),"read window size");
    float area=std::max(1,h-footer);
    float scale=std::min(float(w)/width,area/height);
    SDL_FRect image{(w-width*scale)/2,(area-height*scale)/2,width*scale,height*scale};
    check(SDL_SetRenderDrawColor(r,0,0,0,255) && SDL_RenderClear(r) && SDL_RenderTexture(r,texture.get(),nullptr,&image),
        "draw composite");
    if (named) draw_layout_footer(w,area);
    else {
      check(SDL_SetRenderDrawColor(r,255,255,255,255)
          && SDL_RenderDebugText(r,5,area+3,name_line.c_str())
          && SDL_RenderDebugText(r,5,area+15,sequence_line.c_str())
          && SDL_RenderDebugText(r,5,area+27,source_line.c_str()),"draw review footer");
    }
    check(SDL_RenderPresent(r),"present composite");
  }
};

class Player {
public:
  Player(const Project &p,Devices &devices,std::size_t layout,std::optional<std::int64_t> stop,bool timings)
    :p_(p),devices_(devices),mix_(p),layout_(layout),clock_(picture_clock()),stop_(stop),timings_(timings) {}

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
          if (devices_.switchable && event.type==SDL_EVENT_MOUSE_MOTION) {
            const bool hovered=devices_.hits_switch(event);
            if (hovered!=devices_.hovered) { devices_.hovered=hovered; devices_.redraw(); }
          }
          if (devices_.switchable && event.type==SDL_EVENT_WINDOW_MOUSE_LEAVE && devices_.hovered) {
            devices_.hovered=false;
            devices_.redraw();
          }
          if (devices_.switchable && event.type==SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button==SDL_BUTTON_LEFT) {
            devices_.pressed=devices_.focused=devices_.hits_switch(event);
            devices_.redraw();
          }
          if (devices_.pressed && event.type==SDL_EVENT_MOUSE_BUTTON_UP && event.button.button==SDL_BUTTON_LEFT) {
            devices_.pressed=false;
            if (devices_.hits_switch(event)) switch_layout();
            else devices_.redraw();
          }
          if (event.type!=SDL_EVENT_KEY_DOWN || event.key.repeat) continue;
          switch (event.key.key) {
            case SDLK_ESCAPE: case SDLK_Q: return;
            case SDLK_TAB:
              if (devices_.switchable) { devices_.focused=!devices_.focused; devices_.redraw(); }
              break;
            case SDLK_L:
              if (devices_.switchable) switch_layout();
              break;
            case SDLK_RETURN: case SDLK_KP_ENTER:
              if (devices_.focused) switch_layout();
              break;
            case SDLK_SPACE:
              if (paused_) locate(ended_ ? 0 : current_->request.frame,false);
              else {
                reset_audio();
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
  std::unique_ptr<CompositionClock> picture_clock() const {
    const auto &layout=p_.layouts[layout_];
    CompositionOptions options;
    options.request_at=[this](auto n,const auto &r){return p_.request(n,r.epoch);};
    std::vector<std::shared_ptr<CompositionSource>> sources{review_picture_source(p_,layout)};
    std::vector<CompositionView> views{{unsigned(layout.width),unsigned(layout.height),{0}}};
    return std::make_unique<CompositionClock>(std::move(sources),std::move(views),options);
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
    const auto &layout=p_.layouts[layout_];
    const auto &project=std::get<std::string>(p_.document.at("id").value);
    const auto &name=layout.id.empty() ? project : layout.id;
    std::string label=name+" | Sequence "+timecode(t);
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
    devices_.show(*current_->views.front(),label,name,"Sequence "+timecode(t),"Source   "+source);
    if (timings_ && paused_) std::cerr<<label<<'\n';
  }
  void reset_audio() {
    auto *audio=devices_.audio.get();
    if (audio) check(SDL_PauseAudioStreamDevice(audio) && SDL_ClearAudioStream(audio),"reset audio playhead");
  }
  void locate(std::int64_t frame,bool pause) {
    reset_audio();
    ended_=false;
    if (stop_ && frame==*stop_) { pause=true; stop_.reset(); }
    paused_=pause;
    current_=clock_->evaluate(p_.request(frame,++epoch_));
    origin_=current_->request.first_sample;
    submitted_=origin_;
    if (!paused_) queue_audio(origin_);
    display();
    if (paused_) return;
    anchored_=Clock::now();
    if (devices_.audio) check(SDL_ResumeAudioStreamDevice(devices_.audio.get()),"start audio playback");
  }
  void queue_audio(std::int64_t played) {
    auto *audio=devices_.audio.get();
    if (!audio) return;
    const auto limit=stop_ ? p_.request(*stop_).first_sample : p_.sample_at(p_.finish);
    const auto end=played+std::min(limit-played,std::int64_t(p_.sample_rate/4));
    if (end<=submitted_) return;
    const auto pcm=[&]() {
      auto *profile=PlayProfile::active;
      if (!profile || profile->mix_attempted) return mix_.read("master",submitted_,end);
      profile->mix_attempted=true;
      profile->tap_request_bytes=std::uint64_t(end-submitted_)*p_.audio_channels*sizeof(float);
      PlayTimer timer(&profile->first_mix_ms);
      auto tap=mix_.read("master",submitted_,end);
      profile->mix_ready=true;
      return tap;
    }();
    const auto bytes=(end-submitted_)*p_.audio_channels*sizeof(float);
    check(SDL_PutAudioStreamData(audio,pcm.data(),int(bytes)),"queue timeline PCM");
    submitted_=end;
    if (submitted_==limit) check(SDL_FlushAudioStream(audio),"flush final audio samples");
  }
  std::int64_t played() const {
    if (auto *audio=devices_.audio.get()) {
      int bytes=SDL_GetAudioStreamQueued(audio);
      check(bytes>=0,"read playback clock");
      return submitted_-bytes/(p_.audio_channels*int(sizeof(float)));
    }
    return origin_+std::int64_t(std::chrono::duration<double>(Clock::now()-anchored_).count()*p_.sample_rate);
  }
  void switch_layout() {
    layout_=(layout_+1)%p_.layouts.size();
    clock_=picture_clock();
    if (paused_) {
      current_=clock_->evaluate(current_->request);
      display();
    } else advance(true);
  }
  void advance(bool layout_changed=false) {
    const auto sample=played();
    queue_audio(sample);
    const auto last=p_.output_count()-1;
    auto frame=std::min(stop_.value_or(last),frame_at(Rational(sample,p_.sample_rate)));
    // Keep effect history sequential during ordinary playback when presentation
    // falls behind. A switched view evaluates at the actual transport position.
    if (!layout_changed && !p_.effects.empty()) frame=std::min(frame,current_->request.frame+1);
    if (stop_ && frame==*stop_) {
      stop_.reset();
      paused_=true;
    } else if (frame==last && sample>=p_.sample_at(p_.finish)) {
      paused_=ended_=true;
    }
    if (layout_changed || frame!=current_->request.frame || paused_) {
      current_=clock_->evaluate(p_.request(frame,epoch_));
      display();
    }
  }
  const Project &p_;
  Devices &devices_;
  AudioWindow mix_;
  std::size_t layout_;
  std::unique_ptr<CompositionClock> clock_;
  CompositionLease current_;
  std::optional<std::int64_t> stop_;
  bool timings_,paused_=false,ended_=false;
  std::uint64_t epoch_=0;
  std::int64_t origin_=0,submitted_=0;
  Clock::time_point anchored_;
};
}

void play_command(int argc,char **argv) {
  auto opened=Clock::now();
  if (argc<3) throw Error("invalid_request","/project","play requires a saved sequence");
  std::optional<Rational> start,stop;
  std::optional<std::string> layout_id;
  bool timings=false;
  for (int i=3;i<argc;++i) {
    std::string arg=argv[i];
    if (arg=="--start" && !start && i+1<argc) start=parse_time(argv[++i]);
    else if (arg=="--pause-at" && !stop && i+1<argc) stop=parse_time(argv[++i]);
    else if (arg=="--layout" && !layout_id && i+1<argc) layout_id=argv[++i];
    else if (arg=="--timings" && !timings) timings=true;
    else throw Error("invalid_request","/arguments","unknown, incomplete or repeated play option: "+arg);
  }
  PlayProfile profile(timings);
  auto p=[&] {
    PlayTimer timer(timings ? &profile.load_ms : nullptr);
    return load_project(argv[2]);
  }();
  auto loaded=Clock::now();
  if (!p.sequence) throw Error("invalid_request","/project","play requires a version-2 sequence");
  auto selected=p.default_layout;
  if (layout_id) {
    auto found=std::find_if(p.layouts.begin(),p.layouts.end(),[&](const auto &layout) {
      return !layout.id.empty() && layout.id==*layout_id;
    });
    if (found==p.layouts.end()) throw Error("invalid_request","/layout","unknown layout: "+*layout_id);
    selected=found-p.layouts.begin();
  }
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
  Devices devices(p,p.layouts[selected]);
  Player(p,devices,selected,pause,timings).run(begin,opened,loaded);
}
}
