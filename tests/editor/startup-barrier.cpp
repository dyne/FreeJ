#include <cerrno>
#include <cstdlib>
#include <unistd.h>
#include <dlfcn.h>
#include <cstring>
#include <atomic>
#include <poll.h>
#include <SDL3/SDL.h>
#include <cstdio>
#include <ctime>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include "editor/play_profile.h"
#include <config.h>
#ifdef FREEJ_HAVE_LIBRESSL
#include <openssl/sha.h>
#endif
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/sha.h>
}
#ifdef FREEJ_TEST_WRAP
extern "C" int __real_avformat_find_stream_info(AVFormatContext *,AVDictionary **);
extern "C" int __real_avcodec_receive_frame(AVCodecContext *,AVFrame *);
extern "C" void __real_av_sha_update(AVSHA *,const std::uint8_t *,std::size_t);
#ifdef FREEJ_HAVE_LIBRESSL
extern "C" int __real_SHA256_Update(SHA256_CTX *,const void *,std::size_t);
#define SHA256_Update __wrap_SHA256_Update
#endif
extern "C" SDL_Window *__real_SDL_CreateWindow(const char *,int,int,SDL_WindowFlags);
extern "C" bool __real_SDL_InitSubSystem(SDL_InitFlags);
extern "C" void __real_SDL_QuitSubSystem(SDL_InitFlags);
extern "C" void __real_SDL_DestroyAudioStream(SDL_AudioStream *);
extern "C" SDL_AudioStream *__real_SDL_OpenAudioDeviceStream(SDL_AudioDeviceID,const SDL_AudioSpec *,SDL_AudioStreamCallback,void *);
extern "C" bool __real_SDL_UpdateTexture(SDL_Texture *,const SDL_Rect *,const void *,int);
extern "C" bool __real_SDL_RenderPresent(SDL_Renderer *);
extern "C" int __real_SDL_GetAudioStreamQueued(SDL_AudioStream *);
extern "C" bool __real_SDL_SetWindowTitle(SDL_Window *,const char *);
#define avformat_find_stream_info __wrap_avformat_find_stream_info
#define avcodec_receive_frame __wrap_avcodec_receive_frame
#define av_sha_update __wrap_av_sha_update
#define SDL_CreateWindow __wrap_SDL_CreateWindow
#define SDL_InitSubSystem __wrap_SDL_InitSubSystem
#define SDL_QuitSubSystem __wrap_SDL_QuitSubSystem
#define SDL_DestroyAudioStream __wrap_SDL_DestroyAudioStream
#define SDL_OpenAudioDeviceStream __wrap_SDL_OpenAudioDeviceStream
#define SDL_UpdateTexture __wrap_SDL_UpdateTexture
#define SDL_RenderPresent __wrap_SDL_RenderPresent
#define SDL_GetAudioStreamQueued __wrap_SDL_GetAudioStreamQueued
#define SDL_SetWindowTitle __wrap_SDL_SetWindowTitle
#endif
namespace {
std::atomic<bool> window_created{false};
std::atomic<bool> picture_uploaded{false};
thread_local unsigned probe_depth=0;
std::uint32_t transport_pixel=0;
void screen_trace(const char *event,const std::string &fields={}) {
  const auto *path=std::getenv("FREEJ_TEST_SCREEN_TRACE");
  if (!path) return;
  static std::mutex mutex;
  std::lock_guard lock(mutex);
  timespec now{}; if (::clock_gettime(CLOCK_MONOTONIC,&now)) _exit(133);
  auto *file=std::fopen(path,"a"); if (!file) _exit(134);
  std::fprintf(file,"{\"event\":\"%s\",\"monotonic\":%.9f%s}\n",event,
      double(now.tv_sec)+double(now.tv_nsec)/1000000000,fields.c_str());
  if (std::fclose(file)) _exit(135);
}
void screen_release(const char *name) {
  const auto *release=std::getenv(name);
  if (!release) _exit(130);
  pollfd input{std::atoi(release),POLLIN,0};
  int result;
  do { result=::poll(&input,1,15000); } while (result<0 && errno==EINTR);
  if (result!=1) _exit(131);
  char byte; ssize_t size;
  do { size=::read(input.fd,&byte,1); } while (size<0 && errno==EINTR);
  if (size!=1 || byte!='G') _exit(132);
}
void preparation_notice(char value) {
  if (const auto *notify=std::getenv("FREEJ_TEST_PREPARATION_NOTIFY")) {
    if (::write(std::atoi(notify),&value,1)!=1) _exit(129);
  }
}
}
extern "C" bool SDL_InitSubSystem(SDL_InitFlags flags) {
#ifdef FREEJ_TEST_WRAP
  const auto ok=__real_SDL_InitSubSystem(flags);
#else
  const auto ok=reinterpret_cast<bool (*)(SDL_InitFlags)>(dlsym(RTLD_NEXT,"SDL_InitSubSystem"))(flags);
#endif
  if (flags&SDL_INIT_AUDIO) {
    const auto *driver=SDL_GetCurrentAudioDriver();
    screen_trace("audio_init",std::string(",\"ok\":")+(ok ? "true":"false")+",\"driver\":\""+(driver ? driver:"none")+"\"");
  }
  return ok;
}
extern "C" SDL_AudioStream *SDL_OpenAudioDeviceStream(SDL_AudioDeviceID device,const SDL_AudioSpec *spec,
    SDL_AudioStreamCallback callback,void *data) {
#ifdef FREEJ_TEST_WRAP
  auto *stream=__real_SDL_OpenAudioDeviceStream(device,spec,callback,data);
#else
  auto *stream=reinterpret_cast<SDL_AudioStream *(*)(SDL_AudioDeviceID,const SDL_AudioSpec *,SDL_AudioStreamCallback,void *)>(
      dlsym(RTLD_NEXT,"SDL_OpenAudioDeviceStream"))(device,spec,callback,data);
#endif
  const auto *driver=SDL_GetCurrentAudioDriver();
  screen_trace("audio_open",std::string(",\"opened\":")+(stream ? "true":"false")+",\"driver\":\""+(driver ? driver:"none")+"\"");
  return stream;
}
extern "C" void SDL_DestroyAudioStream(SDL_AudioStream *stream) {
#ifdef FREEJ_TEST_WRAP
  __real_SDL_DestroyAudioStream(stream);
#else
  reinterpret_cast<void (*)(SDL_AudioStream *)>(dlsym(RTLD_NEXT,"SDL_DestroyAudioStream"))(stream);
#endif
  if (stream) screen_trace("audio_destroy");
}
extern "C" void SDL_QuitSubSystem(SDL_InitFlags flags) {
#ifdef FREEJ_TEST_WRAP
  __real_SDL_QuitSubSystem(flags);
#else
  reinterpret_cast<void (*)(SDL_InitFlags)>(dlsym(RTLD_NEXT,"SDL_QuitSubSystem"))(flags);
#endif
  if (flags&SDL_INIT_AUDIO) screen_trace("audio_quit");
}
extern "C" bool SDL_UpdateTexture(SDL_Texture *texture,const SDL_Rect *rect,const void *pixels,int pitch) {
#ifdef FREEJ_TEST_WRAP
  const auto ok=__real_SDL_UpdateTexture(texture,rect,pixels,pitch);
#else
  const auto ok=reinterpret_cast<bool (*)(SDL_Texture *,const SDL_Rect *,const void *,int)>(dlsym(RTLD_NEXT,"SDL_UpdateTexture"))(texture,rect,pixels,pitch);
#endif
  if (ok && !rect && std::getenv("FREEJ_TEST_TRANSPORT_TRACE")) transport_pixel=*static_cast<const std::uint32_t *>(pixels);
  const auto *path=std::getenv("FREEJ_TEST_SCREEN_TEXTURE");
  if (ok && path && !rect && !picture_uploaded && std::getenv("FREEJ_TEST_SCREEN_WIDTH") &&
      pitch==std::atoi(std::getenv("FREEJ_TEST_SCREEN_WIDTH"))*4) {
    const auto *height=std::getenv("FREEJ_TEST_SCREEN_HEIGHT"); if (!height) _exit(136);
    auto *file=std::fopen(path,"wb"); if (!file) _exit(137);
    const auto size=std::size_t(pitch)*std::atoi(height);
    if (std::fwrite(pixels,1,size,file)!=size || std::fclose(file)) _exit(138);
    picture_uploaded=true; screen_trace("picture_upload");
  }
  return ok;
}
extern "C" bool SDL_RenderPresent(SDL_Renderer *renderer) {
#ifdef FREEJ_TEST_WRAP
  const auto ok=__real_SDL_RenderPresent(renderer);
#else
  const auto ok=reinterpret_cast<bool (*)(SDL_Renderer *)>(dlsym(RTLD_NEXT,"SDL_RenderPresent"))(renderer);
#endif
  if (ok && std::getenv("FREEJ_TEST_TRANSPORT_TRACE")) {
    struct stat status{};
    const auto *pcm=std::getenv("SDL_AUDIO_DISK_OUTPUT_FILE");
    const auto bytes=pcm && ::stat(pcm,&status)==0 ? status.st_size : -1;
    screen_trace("transport_present",",\"red\":"+std::to_string((transport_pixel>>16)&255)+
        ",\"pcm_bytes\":"+std::to_string(bytes));
  }
  static bool presented=false;
  if (ok && picture_uploaded && !presented) {
    presented=true; screen_trace("presentation"); preparation_notice('V');
    if (std::getenv("FREEJ_TEST_SCREEN_PRESENT_RELEASE")) screen_release("FREEJ_TEST_SCREEN_PRESENT_RELEASE");
  }
  return ok;
}
extern "C" int SDL_GetAudioStreamQueued(SDL_AudioStream *stream) {
#ifdef FREEJ_TEST_WRAP
  const auto queued=__real_SDL_GetAudioStreamQueued(stream);
#else
  const auto queued=reinterpret_cast<int (*)(SDL_AudioStream *)>(
      dlsym(RTLD_NEXT,"SDL_GetAudioStreamQueued"))(stream);
#endif
  if (queued>=0 && std::getenv("FREEJ_TEST_PREVIEW_OVERRUN")) {
    static std::atomic<bool> jumped=false;
    if (!jumped.exchange(true)) return 0;
  }
  return queued;
}
extern "C" bool SDL_SetWindowTitle(SDL_Window *window,const char *label) {
#ifdef FREEJ_TEST_WRAP
  const auto ok=__real_SDL_SetWindowTitle(window,label);
#else
  const auto ok=reinterpret_cast<bool (*)(SDL_Window *,const char *)>(
      dlsym(RTLD_NEXT,"SDL_SetWindowTitle"))(window,label);
#endif
  if (ok && std::getenv("FREEJ_TEST_PREVIEW_OVERRUN")) {
    const auto *sequence=std::strstr(label,"Sequence ");
    int hours,minutes,seconds,millis;
    if (sequence && std::sscanf(sequence,"Sequence %d:%d:%d.%d",&hours,&minutes,&seconds,&millis)==4)
      screen_trace("preview_tick",",\"millis\":"+std::to_string(((hours*60+minutes)*60+seconds)*1000+millis));
  }
  return ok;
}
extern "C" SDL_Window *SDL_CreateWindow(const char *title,int width,int height,SDL_WindowFlags flags) {
#ifdef FREEJ_TEST_WRAP
  auto *window=__real_SDL_CreateWindow(title,width,height,flags);
#else
  auto *window=reinterpret_cast<SDL_Window *(*)(const char *,int,int,SDL_WindowFlags)>(dlsym(RTLD_NEXT,"SDL_CreateWindow"))(title,width,height,flags);
#endif
  if (window) {
    window_created=true; screen_trace("window"); preparation_notice('W');
    if (std::getenv("FREEJ_TEST_SCREEN_WINDOW_RELEASE")) screen_release("FREEJ_TEST_SCREEN_WINDOW_RELEASE");
  }
  return window;
}
extern "C" int avformat_find_stream_info(AVFormatContext *input,AVDictionary **options) {
  screen_trace("media_probe");
  struct ProbeScope { ProbeScope() { ++probe_depth; } ~ProbeScope() { --probe_depth; } } probe_scope;
  const auto *backpressure=std::getenv("FREEJ_TEST_INTERRUPTIBLE_PROBE_RELEASE");
  if (window_created && backpressure) {
    // Give the test an independent release path, but require the real FFmpeg
    // interrupt callback to settle the held call on the passing path.
    pollfd release{std::atoi(backpressure),POLLIN,0};
    preparation_notice('B');
    for (int attempt=0;attempt<1200;++attempt) {
      if (input->interrupt_callback.callback &&
          input->interrupt_callback.callback(input->interrupt_callback.opaque)) {
        screen_trace("probe_interrupted");
        preparation_notice('C');
        return AVERROR_EXIT;
      }
      if (::poll(&release,1,10)>0) return AVERROR(EIO);
    }
    _exit(139);
  }
  static bool held=false;
  const auto *notify=std::getenv("FREEJ_TEST_STARTUP_NOTIFY");
  const auto *release=std::getenv("FREEJ_TEST_STARTUP_RELEASE");
  if (!held && notify && release) {
    held=true;
    char byte='P'; ssize_t count;
    do { count=::write(std::atoi(notify),&byte,1); } while (count<0 && errno==EINTR);
    if (count!=1) _exit(121);
    screen_trace("pre_window_gate"); screen_release("FREEJ_TEST_STARTUP_RELEASE");
    if (std::getenv("FREEJ_TEST_STARTUP_FAIL")) return AVERROR(EIO);
  }
#ifdef FREEJ_TEST_WRAP
  return __real_avformat_find_stream_info(input,options);
#else
  return reinterpret_cast<int (*)(AVFormatContext *,AVDictionary **)>(dlsym(RTLD_NEXT,"avformat_find_stream_info"))(input,options);
#endif
}
extern "C" int avcodec_receive_frame(AVCodecContext *codec,AVFrame *frame) {
#ifdef FREEJ_TEST_WRAP
  const auto result=__real_avcodec_receive_frame(codec,frame);
#else
  const auto result=reinterpret_cast<int (*)(AVCodecContext *,AVFrame *)>(dlsym(RTLD_NEXT,"avcodec_receive_frame"))(codec,frame);
#endif
  static unsigned preparation_units=0;
  const auto *limit=std::getenv("FREEJ_TEST_SCREEN_FRAME_LIMIT");
  if (result==0 && !probe_depth && codec->codec_type==AVMEDIA_TYPE_VIDEO && window_created && preparation_units<(limit ? unsigned(std::atoi(limit)):1u) &&
      std::getenv("FREEJ_TEST_PREPARATION_NOTIFY")) {
    ++preparation_units;
    screen_trace("decoded_unit_gate",",\"returned_frames\":"+std::to_string(preparation_units));
    preparation_notice('D'); screen_release("FREEJ_TEST_PREPARATION_RELEASE");
  }
  const auto *selected=std::getenv("FREEJ_TEST_WORK_KIND");
  const auto *profile=freej_edit::PlayProfile::active;
  if (result==0 && !probe_depth && !profile && codec->codec_type==AVMEDIA_TYPE_AUDIO &&
      std::getenv("FREEJ_TEST_INDEX_CHECKPOINT_RELEASE")) {
    static unsigned indexed=0;
    if (++indexed==96) {
      preparation_notice('I');
      screen_release("FREEJ_TEST_INDEX_CHECKPOINT_RELEASE");
    }
  }
  static unsigned held=0;
  if (result==0 && selected && profile && held<2) {
    const bool video=std::strcmp(selected,"video")==0 && codec->codec_type==AVMEDIA_TYPE_VIDEO;
    const bool audio=std::strcmp(selected,"audio")==0 && codec->codec_type==AVMEDIA_TYPE_AUDIO;
    const auto count=video ? profile->index_frames : audio ? profile->audio_samples : 0;
    const auto threshold=video ? (held ? 10 : 4) : (held ? 8192 : 2048);
    if (count>=std::uint64_t(threshold)) {
      const auto *notify=std::getenv("FREEJ_TEST_WORK_NOTIFY"),*release=std::getenv("FREEJ_TEST_WORK_RELEASE");
      if (!notify || !release) _exit(123);
      char byte='1'+held++; ssize_t size;
      do { size=::write(std::atoi(notify),&byte,1); } while (size<0 && errno==EINTR);
      if (size!=1) _exit(124);
      do { size=::read(std::atoi(release),&byte,1); } while (size<0 && errno==EINTR);
      if (size!=1 || byte!='G') _exit(125);
    }
  }
  return result;
}
static void hash_gate() {
  const auto *selected=std::getenv("FREEJ_TEST_WORK_KIND");
  const auto *profile=freej_edit::PlayProfile::active;
  static unsigned held=0;
  if (selected && std::strcmp(selected,"hash")==0 && profile && held<2 &&
      profile->hash_bytes>=(held ? 655360u : 65536u)) {
    const auto *notify=std::getenv("FREEJ_TEST_WORK_NOTIFY"),*release=std::getenv("FREEJ_TEST_WORK_RELEASE");
    if (!notify || !release) _exit(126);
    char byte='1'+held++; ssize_t count;
    do { count=::write(std::atoi(notify),&byte,1); } while (count<0 && errno==EINTR);
    if (count!=1) _exit(127);
    do { count=::read(std::atoi(release),&byte,1); } while (count<0 && errno==EINTR);
    if (count!=1 || byte!='G') _exit(128);
  }
}
extern "C" void av_sha_update(AVSHA *sha,const std::uint8_t *bytes,std::size_t size) {
  hash_gate();
#ifdef FREEJ_TEST_WRAP
  __real_av_sha_update(sha,bytes,size);
#else
  reinterpret_cast<void (*)(AVSHA *,const std::uint8_t *,std::size_t)>(dlsym(RTLD_NEXT,"av_sha_update"))(sha,bytes,size);
#endif
}
#ifdef FREEJ_HAVE_LIBRESSL
extern "C" int SHA256_Update(SHA256_CTX *sha,const void *bytes,std::size_t size) {
  hash_gate();
#ifdef FREEJ_TEST_WRAP
  return __real_SHA256_Update(sha,bytes,size);
#else
  return reinterpret_cast<decltype(&SHA256_Update)>(dlsym(RTLD_NEXT,"SHA256_Update"))(sha,bytes,size);
#endif
}
#endif
