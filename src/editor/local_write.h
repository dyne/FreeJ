#ifndef FREEJ_EDITOR_LOCAL_WRITE_H
#define FREEJ_EDITOR_LOCAL_WRITE_H

#include <filesystem>
#include <string_view>

namespace freej_edit {

class LocalWriteLock {
public:
  LocalWriteLock(const std::filesystem::path &target, const char *field, const char *output, const char *name);
  ~LocalWriteLock();
  LocalWriteLock(const LocalWriteLock &) = delete;
  LocalWriteLock &operator=(const LocalWriteLock &) = delete;
private:
  int fd_;
};

void publish_local_file(const std::filesystem::path &target, std::string_view text,
    const char *field, const char *name, bool replace = true);

}
#endif
