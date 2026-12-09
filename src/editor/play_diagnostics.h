#pragma once

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <string_view>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

namespace freej_edit {

// Keep optional player output off blocking pipe and terminal descriptions.
// A dup shares O_NONBLOCK with its original, so reopen independently. The
// caller still owns STDERR_FILENO and its existing flags.
class PlayDiagnostics {
  int nonblocking_=-1;
  bool fifo_=false,terminal_=false,socket_=false;

  PlayDiagnostics() {
    struct stat status{};
    if (::fstat(STDERR_FILENO,&status)!=0) return;
    fifo_=S_ISFIFO(status.st_mode);
    terminal_=::isatty(STDERR_FILENO);
    socket_=S_ISSOCK(status.st_mode);
    if (fifo_ || terminal_) nonblocking_=::open("/proc/self/fd/2",O_WRONLY|O_NONBLOCK|O_CLOEXEC|O_NOCTTY);
  }
  ~PlayDiagnostics() { if (nonblocking_>=0) ::close(nonblocking_); }

  void write_optional(std::string_view line) const {
    if (nonblocking_<0) return;
    sigset_t blocked,previous,pending{};
    if (fifo_) {
      // Suppress only the SIGPIPE generated here if the reader closed. Other
      // writes and threads retain their original signal handling.
      ::sigemptyset(&blocked);
      ::sigaddset(&blocked,SIGPIPE);
      if (::pthread_sigmask(SIG_BLOCK,&blocked,&previous)!=0) return;
      ::sigpending(&pending);
    }
    ssize_t result;
    do { result=::write(nonblocking_,line.data(),line.size()); } while (result<0 && errno==EINTR);
    if (fifo_) {
      if (result<0 && errno==EPIPE && !::sigismember(&pending,SIGPIPE)) {
        const timespec now{};
        while (::sigtimedwait(&blocked,nullptr,&now)<0 && errno==EINTR) {}
      }
      ::pthread_sigmask(SIG_SETMASK,&previous,nullptr);
    }
  }

public:
  static void write(std::string_view line) {
    static const PlayDiagnostics sink;
    if (line.empty()) return;
    if (sink.fifo_ || sink.terminal_) {
      // A pipe record fits one atomic write. Skip it under backpressure.
      sink.write_optional(line);
    } else if (sink.socket_) {
      ::send(STDERR_FILENO,line.data(),line.size(),MSG_DONTWAIT|MSG_NOSIGNAL);
    } else {
      ::flockfile(stderr);
      std::fwrite(line.data(),1,line.size(),stderr);
      std::fflush(stderr);
      ::funlockfile(stderr);
    }
  }

  class Line {
    std::array<char,PIPE_BUF> data_{};
    std::size_t length_=0;

  public:
    template<typename... Args>
    void append(const char *format,Args... args) {
      const auto remaining=data_.size()-length_-1;
      const int count=std::snprintf(data_.data()+length_,remaining+1,format,args...);
      if (count>0) length_+=std::min(std::size_t(count),remaining);
    }
    void emit(bool newline=true) {
      if (newline) data_[length_++]='\n';
      write({data_.data(),length_});
    }
  };

  template<typename... Args>
  static void print(const char *format,Args... args) {
    Line line;
    line.append(format,args...);
    line.emit();
  }
};

}
