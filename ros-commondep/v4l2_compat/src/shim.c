/* v4l2_compat -- a V4L2 capture device, as far as a ROS camera node can tell.
 *
 * The camera is reached through backend.h, implemented over AVFoundation in backend_avf.mm. This
 * file is the V4L2 side: descriptor bookkeeping, the buffer ring, and the ioctl dispatch.
 *
 * WHY NOT libuvc, WHICH THIS FIRST USED
 * libuvc enumerates a UVC camera on macOS and can never open one. The system's own UVC driver claims
 * every video interface; libusb_claim_interface() returns LIBUSB_ERROR_ACCESS, and
 * libusb_detach_kernel_driver() -- the call that makes this work on Linux against uvcvideo -- returns
 * ACCESS too. There is no userspace way to take the device from the system driver. Measured against a
 * Logitech C525: libusb opened the device, reported kernel_driver_active on interfaces 0-3 and
 * refused every claim, while AVFoundation captured 64 frames in 3 s at 1920x1080 from the same
 * camera. AVFoundation also reaches the built-in and Continuity cameras, which are not USB devices.
 *
 * WHAT IT DOES NOT DO
 * Video capture only: no output devices, no overlay, no tuners. Unknown requests return -1/EINVAL as
 * an unsupported ioctl does on Linux, rather than being quietly ignored, so a caller probing for a
 * capability sees it absent instead of seeing a lie.
 *
 * DEVICE NAMING
 * Nodes are configured with paths such as /dev/video0. Those do not exist here, so the index is
 * parsed out and used to pick the Nth camera AVFoundation enumerates. A path that is not
 * /dev/video<N> is handed to the real open().
 */

#define V4L2_COMPAT_NO_SYSCALL_MACROS 1

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <sys/time.h>
#include <unistd.h>

#include "v4l2_compat/backend.h"
#include "linux/videodev2.h"
#include "v4l2_compat/syscall_shim.h"

#define V4L2C_MAX_BUFFERS 32
#define V4L2C_MAX_DEVICES 8
/* Descriptors start far above anything the process will really have open, so one of ours is never
 * mistaken for a real descriptor. */
#define V4L2C_FD_BASE 0x7A000

static char g_last_error[256] = "no error";
static void set_error(const char *what) { snprintf(g_last_error, sizeof(g_last_error), "%s", what); }
const char *v4l2c_last_error(void) { return g_last_error; }

/* One queued frame. Frames arrive on the backend's capture thread and are copied once, here, because
 * the buffer handed over is only valid for the duration of the callback. */
struct v4l2c_frame {
  void    *data;
  size_t   capacity;
  size_t   bytesused;
  uint32_t sequence;
  struct timeval timestamp;
  int      queued;   /* handed back to us by QBUF and free to fill */
  int      ready;    /* holds a frame waiting for DQBUF */
};

struct v4l2c_device {
  int in_use;
  int index;
  v4l2c_backend_device *be;
  int streaming;

  struct v4l2c_frame buffers[V4L2C_MAX_BUFFERS];
  uint32_t buffer_count;
  uint32_t sequence;

  pthread_mutex_t lock;
  pthread_cond_t  frame_ready;
};

static struct v4l2c_device g_devices[V4L2C_MAX_DEVICES];
static pthread_mutex_t g_devices_lock = PTHREAD_MUTEX_INITIALIZER;

static struct v4l2c_device *device_for_fd(int fd)
{
  int slot = fd - V4L2C_FD_BASE;
  if (slot < 0 || slot >= V4L2C_MAX_DEVICES) return NULL;
  if (!g_devices[slot].in_use) return NULL;
  return &g_devices[slot];
}

int v4l2c_owns_fd(int fd) { return device_for_fd(fd) != NULL; }

/* ---- geometry ---------------------------------------------------------------------------- */

static uint32_t bytes_per_line(uint32_t fourcc, uint32_t width)
{
  if (fourcc == V4L2_PIX_FMT_YUYV || fourcc == V4L2_PIX_FMT_UYVY) return width * 2;
  if (fourcc == V4L2_PIX_FMT_GREY) return width;
  if (fourcc == V4L2_PIX_FMT_Y16)  return width * 2;
  if (fourcc == V4L2_PIX_FMT_RGB24 || fourcc == V4L2_PIX_FMT_BGR24) return width * 3;
  if (fourcc == V4L2_PIX_FMT_NV12) return width;
  return 0;  /* compressed: no meaningful stride */
}

static uint32_t size_image(uint32_t fourcc, uint32_t width, uint32_t height)
{
  uint32_t bpl = bytes_per_line(fourcc, width);
  if (fourcc == V4L2_PIX_FMT_NV12) return width * height * 3 / 2;
  if (bpl) return bpl * height;
  return width * height;
}

/* ---- the frame path ----------------------------------------------------------------------- */

static void frame_arrived(const void *data, size_t bytes, void *user)
{
  struct v4l2c_device *d = (struct v4l2c_device *)user;
  if (data == NULL || bytes == 0) return;

  pthread_mutex_lock(&d->lock);
  /* A buffer the caller has given back. If none is free the frame is dropped, which is what a real
   * driver does when the application stops keeping up. */
  struct v4l2c_frame *slot = NULL;
  for (uint32_t i = 0; i < d->buffer_count; ++i) {
    if (d->buffers[i].queued && !d->buffers[i].ready) { slot = &d->buffers[i]; break; }
  }
  if (!slot) { pthread_mutex_unlock(&d->lock); return; }

  if (slot->capacity < bytes) {
    void *grown = realloc(slot->data, bytes);
    if (!grown) { pthread_mutex_unlock(&d->lock); return; }
    slot->data = grown;
    slot->capacity = bytes;
  }
  memcpy(slot->data, data, bytes);
  slot->bytesused = bytes;
  slot->sequence = d->sequence++;
  /* CLOCK_MONOTONIC, not gettimeofday: DQBUF reports V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC below, and
   * a consumer that sees that flag is entitled to assume the stamp never jumps. uvcvideo stamps
   * from the monotonic clock for the same reason. */
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  slot->timestamp.tv_sec = ts.tv_sec;
  slot->timestamp.tv_usec = (suseconds_t)(ts.tv_nsec / 1000);
  slot->ready = 1;

  pthread_cond_signal(&d->frame_ready);
  pthread_mutex_unlock(&d->lock);
}

/* ---- open / close ------------------------------------------------------------------------- */

/* The N in /dev/videoN, or -1 if the path is not one of ours. */
static int parse_device_index(const char *path)
{
  if (!path) return -1;
  if (strstr(path, "/dev/video") != path) return -1;
  const char *digits = path + strlen("/dev/video");
  if (*digits == '\0') return -1;
  for (const char *c = digits; *c; ++c) if (*c < '0' || *c > '9') return -1;
  return atoi(digits);
}

int v4l2c_open(const char *path, int flags, ...)
{
  int index = parse_device_index(path);
  if (index < 0) {
    mode_t mode = 0;
    if (flags & O_CREAT) {
      va_list ap; va_start(ap, flags); mode = (mode_t)va_arg(ap, int); va_end(ap);
    }
    return open(path, flags, mode);
  }

  pthread_mutex_lock(&g_devices_lock);
  int slot = -1;
  for (int i = 0; i < V4L2C_MAX_DEVICES; ++i) if (!g_devices[i].in_use) { slot = i; break; }
  if (slot < 0) {
    pthread_mutex_unlock(&g_devices_lock);
    set_error("no free device slot");
    errno = EMFILE;
    return -1;
  }

  struct v4l2c_device *d = &g_devices[slot];
  memset(d, 0, sizeof(*d));
  pthread_mutex_init(&d->lock, NULL);
  pthread_cond_init(&d->frame_ready, NULL);
  d->index = index;

  char err[200];
  int rc = v4l2c_be_open(index, &d->be, err, sizeof(err));
  if (rc != V4L2C_BE_OK) {
    pthread_mutex_destroy(&d->lock);
    pthread_cond_destroy(&d->frame_ready);
    memset(d, 0, sizeof(*d));
    pthread_mutex_unlock(&g_devices_lock);
    snprintf(g_last_error, sizeof(g_last_error), "%s: %s", path, err);
    /* Mapped so an existing caller branch is taken: ENOENT is what opening a missing /dev/videoN
     * gives on Linux, and EACCES is what a permission refusal gives. */
    switch (rc) {
      case V4L2C_BE_NODEV:  errno = ENOENT; break;
      case V4L2C_BE_ACCESS: errno = EACCES; break;
      case V4L2C_BE_BUSY:   errno = EBUSY;  break;
      default:              errno = EIO;    break;
    }
    return -1;
  }

  d->in_use = 1;
  pthread_mutex_unlock(&g_devices_lock);
  set_error("open ok");
  return V4L2C_FD_BASE + slot;
}

int v4l2c_close(int fd)
{
  struct v4l2c_device *d = device_for_fd(fd);
  if (!d) return close(fd);

  pthread_mutex_lock(&g_devices_lock);
  if (d->streaming) { v4l2c_be_stop(d->be); d->streaming = 0; }
  v4l2c_be_close(d->be);
  for (uint32_t i = 0; i < V4L2C_MAX_BUFFERS; ++i) free(d->buffers[i].data);
  pthread_mutex_destroy(&d->lock);
  pthread_cond_destroy(&d->frame_ready);
  memset(d, 0, sizeof(*d));
  pthread_mutex_unlock(&g_devices_lock);
  return 0;
}

/* ---- ioctl ---------------------------------------------------------------------------------- */

int v4l2c_ioctl(int fd, unsigned long request, ...)
{
  va_list ap; va_start(ap, request);
  void *arg = va_arg(ap, void *);
  va_end(ap);

  struct v4l2c_device *d = device_for_fd(fd);
  if (!d) return ioctl(fd, request, arg);

  switch (request) {

  case VIDIOC_QUERYCAP: {
    struct v4l2_capability *cap = arg;
    memset(cap, 0, sizeof(*cap));
    snprintf((char *)cap->driver, sizeof(cap->driver), "v4l2_compat");
    v4l2c_be_describe(d->be, (char *)cap->card, sizeof(cap->card),
                      (char *)cap->bus_info, sizeof(cap->bus_info));
    cap->version = 0x00050000;
    /* Streaming only. READWRITE is deliberately not claimed: read() is not implemented, and claiming
     * it would send a caller down a path that cannot work. */
    cap->capabilities = V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_STREAMING;
    cap->device_caps = cap->capabilities;
    return 0;
  }

  case VIDIOC_ENUM_FMT: {
    struct v4l2_fmtdesc *f = arg;
    if (f->type != V4L2_BUF_TYPE_VIDEO_CAPTURE) { errno = EINVAL; return -1; }
    uint32_t fourcc = 0;
    if (v4l2c_be_enum_format(d->be, f->index, &fourcc) != V4L2C_BE_OK) {
      errno = EINVAL; return -1;    /* EINVAL ends enumeration, as on Linux */
    }
    f->pixelformat = fourcc;
    f->flags = 0;
    snprintf((char *)f->description, sizeof(f->description), "%c%c%c%c",
             (char)(fourcc & 0xff), (char)((fourcc >> 8) & 0xff),
             (char)((fourcc >> 16) & 0xff), (char)((fourcc >> 24) & 0xff));
    return 0;
  }

  case VIDIOC_ENUM_FRAMESIZES: {
    struct v4l2_frmsizeenum *fs = arg;
    uint32_t w = 0, h = 0;
    if (v4l2c_be_enum_framesize(d->be, fs->pixel_format, fs->index, &w, &h) != V4L2C_BE_OK) {
      errno = EINVAL; return -1;
    }
    fs->type = V4L2_FRMSIZE_TYPE_DISCRETE;
    fs->discrete.width = w;
    fs->discrete.height = h;
    return 0;
  }

  case VIDIOC_ENUM_FRAMEINTERVALS: {
    struct v4l2_frmivalenum *fi = arg;
    uint32_t num = 0, den = 0;
    if (v4l2c_be_enum_frameinterval(d->be, fi->pixel_format, fi->width, fi->height,
                                    fi->index, &num, &den) != V4L2C_BE_OK) {
      errno = EINVAL; return -1;
    }
    fi->type = V4L2_FRMIVAL_TYPE_DISCRETE;
    fi->discrete.numerator = num;
    fi->discrete.denominator = den;
    return 0;
  }

  case VIDIOC_G_FMT: {
    struct v4l2_format *f = arg;
    if (f->type != V4L2_BUF_TYPE_VIDEO_CAPTURE) { errno = EINVAL; return -1; }
    uint32_t fourcc, w, h, fps;
    v4l2c_be_get_format(d->be, &fourcc, &w, &h, &fps);
    memset(&f->fmt.pix, 0, sizeof(f->fmt.pix));
    f->fmt.pix.width = w;
    f->fmt.pix.height = h;
    f->fmt.pix.pixelformat = fourcc;
    f->fmt.pix.field = V4L2_FIELD_NONE;
    f->fmt.pix.bytesperline = bytes_per_line(fourcc, w);
    f->fmt.pix.sizeimage = size_image(fourcc, w, h);
    return 0;
  }

  case VIDIOC_S_FMT: {
    struct v4l2_format *f = arg;
    if (f->type != V4L2_BUF_TYPE_VIDEO_CAPTURE) { errno = EINVAL; return -1; }
    uint32_t cur_fourcc, cur_w, cur_h, cur_fps;
    v4l2c_be_get_format(d->be, &cur_fourcc, &cur_w, &cur_h, &cur_fps);
    if (v4l2c_be_set_format(d->be, f->fmt.pix.pixelformat,
                            f->fmt.pix.width, f->fmt.pix.height,
                            cur_fps) != V4L2C_BE_OK) {
      set_error("the camera does not offer that format and size");
      errno = EINVAL;
      return -1;
    }
    /* Written back, because the device may have adjusted the request -- which is what S_FMT is
     * defined to do, and callers read these fields to size their buffers. */
    uint32_t fourcc, w, h, fps;
    v4l2c_be_get_format(d->be, &fourcc, &w, &h, &fps);
    f->fmt.pix.pixelformat = fourcc;
    f->fmt.pix.width = w;
    f->fmt.pix.height = h;
    f->fmt.pix.field = V4L2_FIELD_NONE;
    f->fmt.pix.bytesperline = bytes_per_line(fourcc, w);
    f->fmt.pix.sizeimage = size_image(fourcc, w, h);
    return 0;
  }

  case VIDIOC_G_PARM: {
    struct v4l2_streamparm *p = arg;
    if (p->type != V4L2_BUF_TYPE_VIDEO_CAPTURE) { errno = EINVAL; return -1; }
    uint32_t fourcc, w, h, fps;
    v4l2c_be_get_format(d->be, &fourcc, &w, &h, &fps);
    memset(&p->parm.capture, 0, sizeof(p->parm.capture));
    p->parm.capture.capability = V4L2_CAP_TIMEPERFRAME;
    p->parm.capture.timeperframe.numerator = 1;
    p->parm.capture.timeperframe.denominator = fps ? fps : 30;
    return 0;
  }

  case VIDIOC_S_PARM: {
    struct v4l2_streamparm *p = arg;
    if (p->type != V4L2_BUF_TYPE_VIDEO_CAPTURE) { errno = EINVAL; return -1; }
    uint32_t num = p->parm.capture.timeperframe.numerator;
    uint32_t den = p->parm.capture.timeperframe.denominator;
    uint32_t fourcc, w, h, fps;
    v4l2c_be_get_format(d->be, &fourcc, &w, &h, &fps);
    if (num && den) {
      v4l2c_be_set_format(d->be, fourcc, w, h, den / num);
      v4l2c_be_get_format(d->be, &fourcc, &w, &h, &fps);
    }
    p->parm.capture.capability = V4L2_CAP_TIMEPERFRAME;
    p->parm.capture.timeperframe.numerator = 1;
    p->parm.capture.timeperframe.denominator = fps ? fps : 30;
    return 0;
  }

  case VIDIOC_REQBUFS: {
    struct v4l2_requestbuffers *r = arg;
    if (r->type != V4L2_BUF_TYPE_VIDEO_CAPTURE) { errno = EINVAL; return -1; }
    if (r->memory != V4L2_MEMORY_MMAP) { errno = EINVAL; return -1; }
    uint32_t want = r->count;
    if (want > V4L2C_MAX_BUFFERS) want = V4L2C_MAX_BUFFERS;
    if (want == 0) {
      pthread_mutex_lock(&d->lock);
      for (uint32_t i = 0; i < d->buffer_count; ++i) {
        free(d->buffers[i].data);
        memset(&d->buffers[i], 0, sizeof(d->buffers[i]));
      }
      d->buffer_count = 0;
      pthread_mutex_unlock(&d->lock);
      return 0;
    }
    uint32_t fourcc, w, h, fps;
    v4l2c_be_get_format(d->be, &fourcc, &w, &h, &fps);
    uint32_t sz = size_image(fourcc, w, h);
    if (!sz) { errno = EINVAL; return -1; }
    pthread_mutex_lock(&d->lock);
    for (uint32_t i = 0; i < want; ++i) {
      free(d->buffers[i].data);
      d->buffers[i].data = calloc(1, sz);
      if (!d->buffers[i].data) {
        pthread_mutex_unlock(&d->lock);
        errno = ENOMEM;
        return -1;
      }
      d->buffers[i].capacity = sz;
      d->buffers[i].bytesused = 0;
      d->buffers[i].queued = 0;
      d->buffers[i].ready = 0;
    }
    d->buffer_count = want;
    pthread_mutex_unlock(&d->lock);
    r->count = want;
    return 0;
  }

  case VIDIOC_QUERYBUF: {
    struct v4l2_buffer *b = arg;
    if (b->index >= d->buffer_count) { errno = EINVAL; return -1; }
    struct v4l2c_frame *f = &d->buffers[b->index];
    b->length = (uint32_t)f->capacity;
    /* The offset is the index: mmap() below resolves it back to this buffer rather than mapping
     * anything, because the memory is already in this process. */
    b->m.offset = b->index;
    b->flags = V4L2_BUF_FLAG_MAPPED;
    b->field = V4L2_FIELD_NONE;
    b->memory = V4L2_MEMORY_MMAP;
    b->type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    return 0;
  }

  case VIDIOC_QBUF: {
    struct v4l2_buffer *b = arg;
    if (b->index >= d->buffer_count) { errno = EINVAL; return -1; }
    pthread_mutex_lock(&d->lock);
    d->buffers[b->index].queued = 1;
    d->buffers[b->index].ready = 0;
    pthread_mutex_unlock(&d->lock);
    return 0;
  }

  case VIDIOC_DQBUF: {
    struct v4l2_buffer *b = arg;
    if (!d->streaming) { errno = EINVAL; return -1; }
    pthread_mutex_lock(&d->lock);
    struct v4l2c_frame *got = NULL;
    uint32_t got_index = 0;
    /* A real driver blocks here unless O_NONBLOCK was given. The timeout keeps a caller from hanging
     * forever on a camera that has stopped sending, and reports EAGAIN, which is what a non-blocking
     * V4L2 device returns when no frame is ready. */
    struct timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += 5;
    while (!got) {
      for (uint32_t i = 0; i < d->buffer_count; ++i) {
        if (d->buffers[i].ready) { got = &d->buffers[i]; got_index = i; break; }
      }
      if (got) break;
      if (pthread_cond_timedwait(&d->frame_ready, &d->lock, &deadline) != 0) break;
    }
    if (!got) {
      pthread_mutex_unlock(&d->lock);
      errno = EAGAIN;
      return -1;
    }
    got->ready = 0;
    got->queued = 0;    /* the caller owns it until it QBUFs it again */
    b->index = got_index;
    b->bytesused = (uint32_t)got->bytesused;
    b->timestamp = got->timestamp;
    b->sequence = got->sequence;
    b->field = V4L2_FIELD_NONE;
    b->flags = V4L2_BUF_FLAG_MAPPED | V4L2_BUF_FLAG_DONE |
               V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC;
    b->memory = V4L2_MEMORY_MMAP;
    b->type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    b->length = (uint32_t)got->capacity;
    b->m.offset = got_index;
    pthread_mutex_unlock(&d->lock);
    return 0;
  }

  case VIDIOC_STREAMON: {
    if (d->streaming) return 0;
    if (!d->buffer_count) { errno = EINVAL; return -1; }
    if (v4l2c_be_start(d->be, frame_arrived, d) != V4L2C_BE_OK) {
      set_error("the capture session would not start");
      errno = EIO;
      return -1;
    }
    d->streaming = 1;
    return 0;
  }

  case VIDIOC_STREAMOFF: {
    if (!d->streaming) return 0;
    v4l2c_be_stop(d->be);
    d->streaming = 0;
    pthread_mutex_lock(&d->lock);
    for (uint32_t i = 0; i < d->buffer_count; ++i) {
      d->buffers[i].ready = 0;
      d->buffers[i].queued = 0;
    }
    pthread_mutex_unlock(&d->lock);
    return 0;
  }

  case VIDIOC_CROPCAP: {
    struct v4l2_cropcap *c = arg;
    if (c->type != V4L2_BUF_TYPE_VIDEO_CAPTURE) { errno = EINVAL; return -1; }
    uint32_t fourcc, w, h, fps;
    v4l2c_be_get_format(d->be, &fourcc, &w, &h, &fps);
    /* There is no cropping here. The whole frame is the bounds and the default, and S_CROP accepts
     * only that rectangle, so a caller resetting cropping succeeds and one asking for a real crop is
     * told no. */
    c->bounds.left = c->bounds.top = 0;
    c->bounds.width = w;
    c->bounds.height = h;
    c->defrect = c->bounds;
    c->pixelaspect.numerator = 1;
    c->pixelaspect.denominator = 1;
    return 0;
  }

  case VIDIOC_G_CROP: {
    struct v4l2_crop *c = arg;
    if (c->type != V4L2_BUF_TYPE_VIDEO_CAPTURE) { errno = EINVAL; return -1; }
    uint32_t fourcc, w, h, fps;
    v4l2c_be_get_format(d->be, &fourcc, &w, &h, &fps);
    c->c.left = c->c.top = 0;
    c->c.width = w;
    c->c.height = h;
    return 0;
  }

  case VIDIOC_S_CROP: {
    struct v4l2_crop *c = arg;
    if (c->type != V4L2_BUF_TYPE_VIDEO_CAPTURE) { errno = EINVAL; return -1; }
    uint32_t fourcc, w, h, fps;
    v4l2c_be_get_format(d->be, &fourcc, &w, &h, &fps);
    if (c->c.left == 0 && c->c.top == 0 && c->c.width == w && c->c.height == h) return 0;
    errno = EINVAL;
    return -1;
  }

  case VIDIOC_QUERYCTRL: {
    struct v4l2_queryctrl *q = arg;
    int32_t mn, mx, st, df;

    /* V4L2_CTRL_FLAG_NEXT_CTRL means "the first control with an id greater than this one", which is
     * how a caller walks the control list without knowing the ids. */
    if (q->id & V4L2_CTRL_FLAG_NEXT_CTRL) {
      static const uint32_t known[] = {
        V4L2_CID_EXPOSURE_AUTO, V4L2_CID_FOCUS_AUTO
      };
      uint32_t after = q->id & ~V4L2_CTRL_FLAG_NEXT_CTRL;
      uint32_t best = 0;
      for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); ++i) {
        if (known[i] <= after) continue;
        if (v4l2c_be_ctrl_range(d->be, known[i], &mn, &mx, &st, &df) != V4L2C_BE_OK) continue;
        if (!best || known[i] < best) best = known[i];
      }
      if (!best) { errno = EINVAL; return -1; }
      q->id = best;
    }

    if (v4l2c_be_ctrl_range(d->be, q->id, &mn, &mx, &st, &df) != V4L2C_BE_OK) {
      /* Reported as present-but-disabled, which is how V4L2 expects a driver to describe a control
       * it knows of and cannot offer. */
      q->flags = V4L2_CTRL_FLAG_DISABLED;
      errno = EINVAL;
      return -1;
    }
    q->type = (q->id == V4L2_CID_FOCUS_AUTO) ? V4L2_CTRL_TYPE_BOOLEAN : V4L2_CTRL_TYPE_INTEGER;
    snprintf((char *)q->name, sizeof(q->name), "control 0x%08x", q->id);
    q->minimum = mn;
    q->maximum = mx;
    q->step = st;
    q->default_value = df;
    q->flags = 0;
    return 0;
  }

  case VIDIOC_QUERYMENU: {
    /* None of the controls here is a menu type, so there is never an entry to return. EINVAL is the
     * correct answer and is what ends a caller's enumeration loop. */
    errno = EINVAL;
    return -1;
  }

  case VIDIOC_G_CTRL: {
    struct v4l2_control *c = arg;
    int32_t v;
    if (v4l2c_be_get_ctrl(d->be, c->id, &v) != V4L2C_BE_OK) { errno = EINVAL; return -1; }
    c->value = v;
    return 0;
  }

  case VIDIOC_S_CTRL: {
    struct v4l2_control *c = arg;
    if (v4l2c_be_set_ctrl(d->be, c->id, c->value) != V4L2C_BE_OK) { errno = EINVAL; return -1; }
    return 0;
  }

  case VIDIOC_G_EXT_CTRLS: {
    struct v4l2_ext_controls *e = arg;
    for (uint32_t i = 0; i < e->count; ++i) {
      int32_t v;
      if (v4l2c_be_get_ctrl(d->be, e->controls[i].id, &v) != V4L2C_BE_OK) {
        e->error_idx = i; errno = EINVAL; return -1;
      }
      e->controls[i].value = v;
    }
    return 0;
  }

  case VIDIOC_S_EXT_CTRLS: {
    struct v4l2_ext_controls *e = arg;
    for (uint32_t i = 0; i < e->count; ++i) {
      if (v4l2c_be_set_ctrl(d->be, e->controls[i].id, e->controls[i].value) != V4L2C_BE_OK) {
        e->error_idx = i; errno = EINVAL; return -1;
      }
    }
    return 0;
  }

  default:
    /* Refused rather than ignored, so a caller probing for something this does not provide sees it
     * absent instead of appearing to succeed. */
    snprintf(g_last_error, sizeof(g_last_error), "unsupported ioctl 0x%lx", request);
    errno = EINVAL;
    return -1;
  }
}

/* ---- mmap ------------------------------------------------------------------------------------ */

void *v4l2c_mmap(void *addr, size_t length, int prot, int flags, int fd, off_t offset)
{
  struct v4l2c_device *d = device_for_fd(fd);
  if (!d) return mmap(addr, length, prot, flags, fd, offset);
  /* The buffers are ordinary heap memory in this process, so there is nothing to map: QUERYBUF put
   * the buffer index in m.offset and the pointer is handed straight back. */
  uint32_t index = (uint32_t)offset;
  if (index >= d->buffer_count || !d->buffers[index].data) {
    errno = EINVAL;
    return MAP_FAILED;
  }
  return d->buffers[index].data;
}

int v4l2c_munmap(void *addr, size_t length)
{
  /* One of our buffers is freed by REQBUFS(0) or close(), not here. */
  for (int i = 0; i < V4L2C_MAX_DEVICES; ++i) {
    if (!g_devices[i].in_use) continue;
    for (uint32_t b = 0; b < g_devices[i].buffer_count; ++b)
      if (g_devices[i].buffers[b].data == addr) return 0;
  }
  return munmap(addr, length);
}

int v4l2c_select(int nfds, void *readfds, void *writefds, void *exceptfds, void *timeout)
{
  /* A caller typically selects on the camera fd before DQBUF. Ours is not a real descriptor and
   * cannot be waited on, so it is reported readable at once and DQBUF does the blocking, which it
   * does on a condition variable with its own timeout. */
  fd_set *rd = (fd_set *)readfds;
  if (rd) {
    for (int i = 0; i < V4L2C_MAX_DEVICES; ++i) {
      if (!g_devices[i].in_use) continue;
      int fd = V4L2C_FD_BASE + i;
      if (fd < FD_SETSIZE && FD_ISSET(fd, rd)) return 1;
    }
  }
  return select(nfds, (fd_set *)readfds, (fd_set *)writefds, (fd_set *)exceptfds,
                (struct timeval *)timeout);
}
