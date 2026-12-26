/* Exercises everything that does not need a camera attached, which is what CI runners have.
 * A machine WITH a camera runs the same binary and covers more, so this is not a mock: it is the
 * real shim, asked only the questions that have an answer with no device present. */
#define V4L2_COMPAT_NO_SYSCALL_MACROS 1
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "linux/videodev2.h"
#include "v4l2_compat/syscall_shim.h"

static int failures = 0;
static void check(int cond, const char *what)
{
  printf("%s %s\n", cond ? "ok  " : "FAIL", what);
  if (!cond) ++failures;
}

int main(void)
{
  /* A path that is not a camera must reach the real open(), untouched. This is what makes the
   * macros in syscall_shim.h safe to apply to a whole translation unit. */
  int fd = v4l2c_open("/etc/hosts", O_RDONLY);
  check(fd >= 0, "non-camera path falls through to the real open()");
  check(!v4l2c_owns_fd(fd), "a real descriptor is not claimed by the shim");
  if (fd >= 0) v4l2c_close(fd);

  int missing = v4l2c_open("/dev/video99", O_RDWR);
  check(missing < 0, "a camera index that does not exist fails");
  check(errno == ENOENT, "and reports ENOENT, as a missing /dev/videoN does on Linux");

  /* Opening camera 0 succeeds only where one is attached. Both outcomes are legitimate, so the
   * test asserts the contract each way rather than requiring hardware. */
  int cam = v4l2c_open("/dev/video0", O_RDWR);
  if (cam < 0) {
    printf("ok   no camera attached: open failed cleanly (%s)\n", v4l2c_last_error());
    check(errno == ENOENT || errno == EACCES || errno == EBUSY,
          "and the errno is one a caller can act on");
  } else {
    check(v4l2c_owns_fd(cam), "a camera descriptor is claimed by the shim");

    struct v4l2_capability cap;
    check(v4l2c_ioctl(cam, VIDIOC_QUERYCAP, &cap) == 0, "VIDIOC_QUERYCAP");
    check((cap.capabilities & V4L2_CAP_VIDEO_CAPTURE) != 0, "capture capability is claimed");
    check((cap.capabilities & V4L2_CAP_STREAMING) != 0, "streaming capability is claimed");
    check((cap.capabilities & V4L2_CAP_READWRITE) == 0,
          "read/write is NOT claimed, because read() is not implemented");
    printf("     card=%s bus=%s\n", cap.card, cap.bus_info);

    int formats = 0;
    for (uint32_t i = 0; i < 32; ++i) {
      struct v4l2_fmtdesc f; memset(&f, 0, sizeof(f));
      f.index = i; f.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      if (v4l2c_ioctl(cam, VIDIOC_ENUM_FMT, &f) != 0) break;
      ++formats;
      printf("     format %u: %s\n", i, f.description);
    }
    check(formats > 0, "VIDIOC_ENUM_FMT returns at least one format");

    struct v4l2_format fmt; memset(&fmt, 0, sizeof(fmt));
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    check(v4l2c_ioctl(cam, VIDIOC_G_FMT, &fmt) == 0, "VIDIOC_G_FMT");

    /* An unsupported request must be refused, not silently accepted. */
    check(v4l2c_ioctl(cam, 0xDEADBEEF, &fmt) == -1 && errno == EINVAL,
          "an unknown ioctl returns -1/EINVAL rather than pretending to succeed");

    v4l2c_close(cam);
  }

  printf("\n%s (%d failure%s)\n", failures ? "FAILED" : "PASSED",
         failures, failures == 1 ? "" : "s");
  return failures ? 1 : 0;
}
