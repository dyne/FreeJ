#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifdef FREEJ_TEST_WRAP
int __real_fsync(int fd);
int __real_close(int fd);
#define fsync __wrap_fsync
#define close __wrap_close
#endif

/* Test-only preload: hold a successful final sync/close until the parent has
 * delivered cancellation, then release the real operation. No renderer hook. */
static int completed_fd = -1;
static void barrier(const char *operation)
{
    const char *selected = getenv("FREEJ_TEST_PUBLICATION_OPERATION");
    if (!selected || strcmp(selected, operation) != 0)
        return;
    const char *notify = getenv("FREEJ_TEST_PUBLICATION_NOTIFY");
    const char *release = getenv("FREEJ_TEST_PUBLICATION_RELEASE");
    if (!notify || !release)
        _exit(121);
    char byte = 'R';
    ssize_t status;
    do { status = write(atoi(notify), &byte, 1); } while (status < 0 && errno == EINTR);
    if (status != 1)
        _exit(122);
    do { status = read(atoi(release), &byte, 1); } while (status < 0 && errno == EINTR);
    if (status != 1 || byte != 'G')
        _exit(123);
}

int fsync(int fd)
{
#ifdef FREEJ_TEST_WRAP
    int (*real_fsync)(int) = __real_fsync;
#else
    int (*real_fsync)(int) = dlsym(RTLD_NEXT, "fsync");
#endif
    if (!real_fsync)
        _exit(124);
    completed_fd = fd;
    barrier("fsync");
    return real_fsync(fd);
}

int close(int fd)
{
#ifdef FREEJ_TEST_WRAP
    int (*real_close)(int) = __real_close;
#else
    int (*real_close)(int) = dlsym(RTLD_NEXT, "close");
#endif
    if (!real_close)
        _exit(125);
    if (fd == completed_fd) {
        completed_fd = -1;
        barrier("close");
    }
    return real_close(fd);
}
