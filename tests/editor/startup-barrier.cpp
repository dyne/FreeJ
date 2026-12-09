#include <cerrno>
#include <cstdlib>
#include <unistd.h>
#include <dlfcn.h>
#include <cstring>
#include "editor/play_profile.h"
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/sha.h>
}
#ifdef FREEJ_TEST_WRAP
extern "C" int __real_avformat_find_stream_info(AVFormatContext *,AVDictionary **);
extern "C" int __real_avcodec_receive_frame(AVCodecContext *,AVFrame *);
extern "C" void __real_av_sha_update(AVSHA *,const std::uint8_t *,std::size_t);
#define avformat_find_stream_info __wrap_avformat_find_stream_info
#define avcodec_receive_frame __wrap_avcodec_receive_frame
#define av_sha_update __wrap_av_sha_update
#endif
extern "C" int avformat_find_stream_info(AVFormatContext *input,AVDictionary **options) {
  static bool held=false;
  const auto *notify=std::getenv("FREEJ_TEST_STARTUP_NOTIFY");
  const auto *release=std::getenv("FREEJ_TEST_STARTUP_RELEASE");
  if (!held && notify && release) {
    held=true;
    char byte='P'; ssize_t count;
    do { count=::write(std::atoi(notify),&byte,1); } while (count<0 && errno==EINTR);
    if (count!=1) _exit(121);
    do { count=::read(std::atoi(release),&byte,1); } while (count<0 && errno==EINTR);
    if (count!=1 || byte!='G') _exit(122);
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
  const auto *selected=std::getenv("FREEJ_TEST_WORK_KIND");
  const auto *profile=freej_edit::PlayProfile::active;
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
extern "C" void av_sha_update(AVSHA *sha,const std::uint8_t *bytes,std::size_t size) {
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
#ifdef FREEJ_TEST_WRAP
  __real_av_sha_update(sha,bytes,size);
#else
  reinterpret_cast<void (*)(AVSHA *,const std::uint8_t *,std::size_t)>(dlsym(RTLD_NEXT,"av_sha_update"))(sha,bytes,size);
#endif
}
