/* Exercises the shim end to end.
 *
 * The earlier version of this test is the reason a backend that could never open a camera shipped
 * looking verified: it only ever ran where no camera was attached, and "no camera" and "camera
 * present but unopenable" both surface as a failed open. So this one first asks the shim how many
 * cameras it can see, and then asserts the matching contract -- including, when one is attached, a
 * real frame through STREAMON and DQBUF. A run with no camera still passes, and says so plainly
 * rather than quietly covering less.
 */
#define V4L2_COMPAT_NO_SYSCALL_MACROS 1
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include "linux/videodev2.h"
#include "v4l2_compat/syscall_shim.h"

static int failures = 0;
static int checks = 0;
static void check(int cond, const char *what)
{
  ++checks;
  printf("%s %s\n", cond ? "ok  " : "FAIL", what);
  if (!cond) ++failures;
}

int main(void)
{
  int fd = v4l2c_open("/etc/hosts", O_RDONLY);
  check(fd >= 0, "a non-camera path falls through to the real open()");
  check(!v4l2c_owns_fd(fd), "and the descriptor it returns is not claimed by the shim");
  if (fd >= 0) v4l2c_close(fd);

  int missing = v4l2c_open("/dev/video99", O_RDWR);
  check(missing < 0, "a camera index that does not exist fails");
  /* ENOENT normally, but EACCES when this process has no camera permission: the backend checks
   * authorization before it enumerates, because without permission there is no device list to index
   * into and "no such camera" cannot honestly be distinguished from "not allowed to look". Both are
   * correct answers, and a CI runner -- where authorization is never granted -- only ever sees the
   * second, so asserting ENOENT alone fails there for the wrong reason. */
  check(errno == ENOENT || errno == EACCES,
        errno == EACCES
          ? "and reports EACCES, because camera permission is denied for this process"
          : "and reports ENOENT, as a missing /dev/videoN does on Linux");

  int cam = v4l2c_open("/dev/video0", O_RDWR);
  if (cam < 0) {
    printf("\n--- no camera opened: %s\n", v4l2c_last_error());
    check(errno == ENOENT || errno == EACCES || errno == EBUSY,
          "the failure reports an errno a caller can act on");
    if (errno == EACCES) {
      printf("     (EACCES means the camera privacy permission, not a missing device:\n"
             "      System Settings > Privacy & Security > Camera)\n");
    }
    printf("\n%s (%d of %d checks, %d failure%s) -- streaming NOT covered on this run\n",
           failures ? "FAILED" : "PASSED", checks - failures, checks,
           failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
  }

  printf("\n--- a camera opened; the streaming path is covered on this run\n");
  check(v4l2c_owns_fd(cam), "a camera descriptor is claimed by the shim");

  struct v4l2_capability cap;
  check(v4l2c_ioctl(cam, VIDIOC_QUERYCAP, &cap) == 0, "VIDIOC_QUERYCAP");
  check((cap.capabilities & V4L2_CAP_VIDEO_CAPTURE) != 0, "capture capability is claimed");
  check((cap.capabilities & V4L2_CAP_STREAMING) != 0, "streaming capability is claimed");
  check((cap.capabilities & V4L2_CAP_READWRITE) == 0,
        "read/write is NOT claimed, because read() is not implemented");
  printf("     card=%s bus=%s\n", cap.card, cap.bus_info);

  uint32_t first_fmt = 0;
  int formats = 0;
  for (uint32_t i = 0; i < 32; ++i) {
    struct v4l2_fmtdesc f; memset(&f, 0, sizeof(f));
    f.index = i; f.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (v4l2c_ioctl(cam, VIDIOC_ENUM_FMT, &f) != 0) break;
    if (!formats) first_fmt = f.pixelformat;
    ++formats;
    printf("     format %u: %s\n", i, f.description);
  }
  check(formats > 0, "VIDIOC_ENUM_FMT returns at least one format");

  uint32_t w = 0, h = 0;
  struct v4l2_frmsizeenum fs; memset(&fs, 0, sizeof(fs));
  fs.index = 0; fs.pixel_format = first_fmt;
  if (v4l2c_ioctl(cam, VIDIOC_ENUM_FRAMESIZES, &fs) == 0) {
    w = fs.discrete.width; h = fs.discrete.height;
    printf("     first frame size: %ux%u\n", w, h);
  }
  check(w > 0 && h > 0, "VIDIOC_ENUM_FRAMESIZES returns a usable size");

  struct v4l2_format fmt; memset(&fmt, 0, sizeof(fmt));
  fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
  fmt.fmt.pix.pixelformat = first_fmt;
  fmt.fmt.pix.width = w;
  fmt.fmt.pix.height = h;
  check(v4l2c_ioctl(cam, VIDIOC_S_FMT, &fmt) == 0, "VIDIOC_S_FMT with an enumerated format");
  check(fmt.fmt.pix.sizeimage > 0, "and S_FMT writes back a usable sizeimage");
  printf("     negotiated: %ux%u sizeimage=%u bytesperline=%u\n",
         fmt.fmt.pix.width, fmt.fmt.pix.height, fmt.fmt.pix.sizeimage, fmt.fmt.pix.bytesperline);

  struct v4l2_requestbuffers req; memset(&req, 0, sizeof(req));
  req.count = 4; req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; req.memory = V4L2_MEMORY_MMAP;
  check(v4l2c_ioctl(cam, VIDIOC_REQBUFS, &req) == 0 && req.count > 0, "VIDIOC_REQBUFS");

  void *mapped[8] = {0};
  int mapped_ok = 1;
  for (uint32_t i = 0; i < req.count && i < 8; ++i) {
    struct v4l2_buffer b; memset(&b, 0, sizeof(b));
    b.index = i; b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; b.memory = V4L2_MEMORY_MMAP;
    if (v4l2c_ioctl(cam, VIDIOC_QUERYBUF, &b) != 0) { mapped_ok = 0; break; }
    mapped[i] = v4l2c_mmap(NULL, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, cam, b.m.offset);
    if (mapped[i] == MAP_FAILED) { mapped_ok = 0; break; }
    if (v4l2c_ioctl(cam, VIDIOC_QBUF, &b) != 0) { mapped_ok = 0; break; }
  }
  check(mapped_ok, "every buffer is QUERYBUF'd, mapped and queued");

  int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
  check(v4l2c_ioctl(cam, VIDIOC_STREAMON, &type) == 0, "VIDIOC_STREAMON");

  /* The real question: does a frame come back, with plausible contents. */
  int got = 0;
  uint32_t bytes = 0;
  for (int attempt = 0; attempt < 10 && !got; ++attempt) {
    struct v4l2_buffer b; memset(&b, 0, sizeof(b));
    b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; b.memory = V4L2_MEMORY_MMAP;
    if (v4l2c_ioctl(cam, VIDIOC_DQBUF, &b) == 0) {
      got = 1;
      bytes = b.bytesused;
      v4l2c_ioctl(cam, VIDIOC_QBUF, &b);
    }
  }
  check(got, "VIDIOC_DQBUF returns a frame");
  check(bytes >= fmt.fmt.pix.sizeimage / 2,
        "and the frame is of a plausible size for the negotiated format");
  printf("     frame: %u bytes (sizeimage %u)\n", bytes, fmt.fmt.pix.sizeimage);

  check(v4l2c_ioctl(cam, VIDIOC_STREAMOFF, &type) == 0, "VIDIOC_STREAMOFF");

  check(v4l2c_ioctl(cam, 0xDEADBEEF, &fmt) == -1 && errno == EINVAL,
        "an unknown ioctl returns -1/EINVAL rather than pretending to succeed");

  v4l2c_close(cam);
  printf("\n%s (%d of %d checks, %d failure%s)\n",
         failures ? "FAILED" : "PASSED", checks - failures, checks,
         failures, failures == 1 ? "" : "s");
  return failures ? 1 : 0;
}
