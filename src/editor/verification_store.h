#ifndef FREEJ_EDITOR_VERIFICATION_STORE_H
#define FREEJ_EDITOR_VERIFICATION_STORE_H
#include "json.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <memory>
#include <type_traits>
#include <unistd.h>

namespace freej_edit {
// Replayable analysis records, never decoded media. A fixed cache preserves
// the existing exact multi-pass gates/correlation without duration-sized RAM.
template<class T> class VerificationStore {
  static_assert(std::is_trivially_copyable_v<T>);
  static_assert(sizeof(off_t)>=8,"verification requires wide file offsets");
  struct Close { void operator()(FILE *f) const { if (f) std::fclose(f); } };
  std::unique_ptr<FILE,Close> file_;
  std::uint64_t size_=0;
  mutable std::uint64_t cache_begin_=0;
  mutable std::size_t cached_=0;
  mutable std::array<T,256> cache_{};
  [[noreturn]] static void fail() {
    throw Error("unavailable_capability","/verification/storage","cannot create, seek, read or write verification scratch records; check temporary storage");
  }
public:
  VerificationStore() {
    std::error_code ec;
    auto directory=std::filesystem::temp_directory_path(ec);
    if (ec) fail();
    auto pattern=(directory/"freej-verify-XXXXXX").string();
    std::vector<char> name(pattern.begin(),pattern.end()); name.push_back(0);
    int fd=mkstemp(name.data());
    if (fd<0) fail();
    if (unlink(name.data())<0) { close(fd); fail(); }
    FILE *f=fdopen(fd,"w+b");
    if (!f) { close(fd); fail(); }
    file_.reset(f);
    // Surface even a final short write before a report can return success.
    // The explicit read cache below supplies the bounded buffering.
    if (setvbuf(file_.get(),nullptr,_IONBF,0)!=0) fail();
  }
  void push_back(const T &value) {
    if (size_>=std::uint64_t(std::numeric_limits<off_t>::max())/sizeof(T)) fail();
    if (fseeko(file_.get(),off_t(size_*sizeof(T)),SEEK_SET)!=0 ||
        std::fwrite(&value,sizeof(T),1,file_.get())!=1) fail();
    ++size_; cached_=0;
  }
  std::uint64_t size() const { return size_; }
  T operator[](std::uint64_t i) const {
    if (i>=size_) fail();
    if (!cached_ || i<cache_begin_ || i>=cache_begin_+cached_) {
      cache_begin_=i-i%cache_.size();
      cached_=std::size_t(std::min<std::uint64_t>(cache_.size(),size_-cache_begin_));
      if (fseeko(file_.get(),off_t(cache_begin_*sizeof(T)),SEEK_SET)!=0 ||
          std::fread(cache_.data(),sizeof(T),cached_,file_.get())!=cached_) fail();
    }
    return cache_[std::size_t(i-cache_begin_)];
  }
};
}
#endif
