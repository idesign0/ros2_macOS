/* v4l2_compat/syscall_shim.h -- the entry points a V4L2 capture node calls instead of the syscalls,
 * on a platform that has no V4L2.
 *
 * Call these explicitly at the sites that talk to the camera. Each one decides whether the call
 * concerns a device this package owns -- by path for v4l2c_open(), by descriptor for the rest -- and
 * hands anything else to the real syscall unchanged, so a node that also opens a calibration file can
 * route that through v4l2c_open() too and see no difference.
 *
 * There are deliberately NO `#define open v4l2c_open` style macros here, and they must not be added.
 * A macro like that rewrites every identifier spelled `open` in the translation unit, not just the
 * syscall: in a C++ file that includes <fstream> it silently renames std::basic_filebuf::open, and
 * the result is a link failure against a member function that was never meant to be touched --
 * "undefined symbol: std::__1::basic_filebuf<...>::v4l2c_open(char const*, unsigned int)". The
 * delegation above makes the FUNCTIONS safe to call for any path or descriptor; it does nothing about
 * names that merely collide. In the nodes this package serves there are only a handful of call
 * sites, so naming them explicitly is both clearer and the only correct option.
 */
#ifndef V4L2_COMPAT_SYSCALL_SHIM_H
#define V4L2_COMPAT_SYSCALL_SHIM_H

#include <stddef.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

int   v4l2c_open(const char *path, int flags, ...);
int   v4l2c_close(int fd);
int   v4l2c_ioctl(int fd, unsigned long request, ...);
void *v4l2c_mmap(void *addr, size_t length, int prot, int flags, int fd, off_t offset);
int   v4l2c_munmap(void *addr, size_t length);
int   v4l2c_select(int nfds, void *readfds, void *writefds, void *exceptfds, void *timeout);

/* True if this descriptor is one of ours. Useful to a caller that wants to branch explicitly rather
 * than rely on the macros. */
int   v4l2c_owns_fd(int fd);

/* Human-readable name of the last failure, for logging. Never NULL. */
const char *v4l2c_last_error(void);

#ifdef __cplusplus
}
#endif

#endif /* V4L2_COMPAT_SYSCALL_SHIM_H */
