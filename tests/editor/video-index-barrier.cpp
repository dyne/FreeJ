#include "editor/play_profile.h"
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <unistd.h>
#include <dlfcn.h>
extern "C" {
#include <libavcodec/avcodec.h>
}

namespace {
void gate(const char *phase) {
  const auto *selected=std::getenv("FREEJ_TEST_INDEX_GATE");
  if (!selected || std::strcmp(selected,phase)!=0) return;
  const auto *notify=std::getenv("FREEJ_TEST_INDEX_NOTIFY"),*release=std::getenv("FREEJ_TEST_INDEX_RELEASE");
  if (!notify || !release) _exit(121);
  char byte=phase[0]; ssize_t count;
  do { count=::write(std::atoi(notify),&byte,1); } while (count<0 && errno==EINTR);
  if (count!=1) _exit(122);
  do { count=::read(std::atoi(release),&byte,1); } while (count<0 && errno==EINTR);
  if (count!=1 || byte!='G') _exit(123);
}
}
#ifdef FREEJ_TEST_WRAP
extern "C" int __real_fsync(int);
extern "C" int __real_rename(const char *,const char *);
extern "C" int __real_avcodec_receive_frame(AVCodecContext *,AVFrame *);
#define fsync __wrap_fsync
#define rename __wrap_rename
#define avcodec_receive_frame __wrap_avcodec_receive_frame
#endif
extern "C" int fsync(int fd) {
  gate("fsync");
  if (std::getenv("FREEJ_TEST_INDEX_FAIL_FSYNC")) { errno=EIO; return -1; }
#ifdef FREEJ_TEST_WRAP
  return __real_fsync(fd);
#else
  return reinterpret_cast<int (*)(int)>(dlsym(RTLD_NEXT,"fsync"))(fd);
#endif
}
extern "C" int rename(const char *from,const char *to) {
  if (std::strstr(from,".freej-video-index-")) gate("rename");
  if (std::getenv("FREEJ_TEST_INDEX_FAIL_RENAME")) { errno=EIO; return -1; }
#ifdef FREEJ_TEST_WRAP
  return __real_rename(from,to);
#else
  return reinterpret_cast<int (*)(const char *,const char *)>(dlsym(RTLD_NEXT,"rename"))(from,to);
#endif
}
extern "C" int avcodec_receive_frame(AVCodecContext *codec,AVFrame *frame) {
#ifdef FREEJ_TEST_WRAP
  const auto result=__real_avcodec_receive_frame(codec,frame);
#else
  const auto result=reinterpret_cast<int (*)(AVCodecContext *,AVFrame *)>(dlsym(RTLD_NEXT,"avcodec_receive_frame"))(codec,frame);
#endif
  // The actual scanner increments this thread-local counter after consuming a
  // picture. Probe decoder calls have zero scanned frames and cannot trip it.
  const auto *profile=freej_edit::PlayProfile::active;
  if (result==0 && profile && profile->index_frames==4) gate("decode");
  return result;
}
