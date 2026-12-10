#include "local_write.h"
#include "json.h"
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace freej_edit {
namespace {
[[noreturn]] void io(const char *field, const std::string &operation, int error) {
  throw Error("output_error",field,operation+": "+std::strerror(error));
}

struct PendingFile {
  int fd;
  const char *path;
  ~PendingFile() {
    if (fd>=0) ::close(fd);
    if (path) ::unlink(path);
  }
};
}

LocalWriteLock::LocalWriteLock(const std::filesystem::path &target, const char *field,
    const char *output, const char *name) {
  const auto path=target.parent_path()/("."+target.filename().string()+".freej-lock");
  fd_=::open(path.c_str(),O_RDWR|O_CREAT|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK,0600);
  if (fd_<0) io(output,std::string("open ")+name+" lock",errno);
  struct stat status{};
  if (::fstat(fd_,&status)<0 || !S_ISREG(status.st_mode)) {
    ::close(fd_);
    throw Error("invalid_request",field,"lock must be a regular file");
  }
  int result;
  do { result=::flock(fd_,LOCK_EX); } while (result<0 && errno==EINTR);
  if (result<0) {
    const int error=errno;
    ::close(fd_);
    io(output,std::string("lock ")+name,error);
  }
}

LocalWriteLock::~LocalWriteLock() { ::close(fd_); }

void publish_local_file(const std::filesystem::path &target, std::string_view text,
    const char *field, const char *name, bool replace) {
  auto pending=(target.parent_path()/("."+target.filename().string()+".freej-edit-XXXXXX")).string();
  PendingFile file{::mkstemp(pending.data()),nullptr};
  if (file.fd<0) io(field,"create pending file",errno);
  file.path=pending.c_str();
  std::size_t offset=0;
  while (offset<text.size()) {
    const auto count=::write(file.fd,text.data()+offset,text.size()-offset);
    if (count<0 && errno==EINTR) continue;
    if (count<=0) io(field,"write pending file",count<0 ? errno : EIO);
    offset+=std::size_t(count);
  }
  if (::fsync(file.fd)<0) io(field,"sync pending file",errno);
  const int handle=file.fd;
  file.fd=-1;
  if (::close(handle)<0) io(field,"close pending file",errno);
  if (!replace) {
    if (::link(file.path,target.c_str())<0) io(field,std::string("publish ")+name,errno);
  } else {
    if (::rename(file.path,target.c_str())<0) io(field,std::string("publish ")+name,errno);
    file.path=nullptr;
  }
}

}
