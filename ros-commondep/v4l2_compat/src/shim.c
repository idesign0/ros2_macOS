/* v4l2_compat -- a V4L2 capture device, as far as a ROS camera node can tell, backed by libuvc.
 *
 * WHY libuvc AND NOT AVFoundation
 * USB Video Class is the protocol Linux's uvcvideo driver speaks to these cameras; V4L2 is the
 * interface it presents on top. Going to libuvc therefore maps like for like -- format descriptors,
 * frame intervals and unit controls each have a direct counterpart -- where AVFoundation would mean
 * reconstructing them from a higher-level capture API. It is also plain C, and it runs over libusb,
 * so enumeration, format negotiation and every error path can be exercised on a machine with no
 * camera attached. That last point is why this is testable at all in CI.
 *
 * WHAT IT DOES NOT DO
 * It serves video capture from a UVC camera, and nothing else: no output devices, no overlay, no
 * non-UVC camera, and no tuners. Unknown requests return -1/EINVAL exactly as an unsupported ioctl
 * does on Linux, rather than being quietly ignored, so a caller probing for a capability sees it
 * absent instead of seeing a lie.
 *
 * DEVICE NAMING
 * Nodes are configured with paths such as /dev/video0. Those paths do not exist here, so the index
 * is parsed out and used to pick the Nth camera libuvc enumerates. A path that is not /dev/video<N>
 * is passed to the real open(), which keeps the macros in syscall_shim.h safe to apply broadly.
 */

#define V4L2_COMPAT_NO_SYSCALL_MACROS 1

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <unistd.h>
#include <pthread.h>

#include <libuvc/libuvc.h>

#include "linux/videodev2.h"
#include "v4l2_compat/syscall_shim.h"

#define V4L2C_MAX_BUFFERS 32
#define V4L2C_MAX_DEVICES 8
/* Descriptors handed out start here, far above anything the process will have open, so a value of
 * ours is never mistaken for a real descriptor. */
#define V4L2C_FD_BASE 0x7A000

static char g_last_error[256] = "no error";

static void set_error(const char *what, uvc_error_t err)
{
  if (err == UVC_SUCCESS) snprintf(g_last_error, sizeof(g_last_error), "%s", what);
  else snprintf(g_last_error, sizeof(g_last_error), "%s: %s", what, uvc_strerror(err));
}

const char *v4l2c_last_error(void) { return g_last_error; }

/* One queued frame. Frames arrive on libuvc's callback thread and are copied once, here, because the
 * buffer libuvc hands over is only valid for the duration of the callback. */
struct v4l2c_frame {
  void    *data;
  size_t   capacity;
  size_t   bytesused;
  uint32_t sequence;
  struct timeval timestamp;
  int      queued;   /* owned by the caller (QBUF'd) and free to fill */
  int      ready;    /* holds a frame waiting to be DQBUF'd */
};

struct v4l2c_device {
  int in_use;
  int index;

  uvc_context_t       *ctx;
  uvc_device_t        *dev;
  uvc_device_handle_t *handle;
  uvc_stream_ctrl_t    ctrl;

  int streaming;
  uint32_t pixelformat;
  uint32_t width, height;
  uint32_t fps;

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

/* ---- format mapping ---------------------------------------------------------------------- */

static uint32_t fourcc_from_uvc(enum uvc_frame_format f)
{
  switch (f) {
    case UVC_FRAME_FORMAT_YUYV:  return V4L2_PIX_FMT_YUYV;
    case UVC_FRAME_FORMAT_UYVY:  return V4L2_PIX_FMT_UYVY;
    case UVC_FRAME_FORMAT_MJPEG: return V4L2_PIX_FMT_MJPEG;
    case UVC_FRAME_FORMAT_GRAY8: return V4L2_PIX_FMT_GREY;
    case UVC_FRAME_FORMAT_GRAY16:return V4L2_PIX_FMT_Y16;
    case UVC_FRAME_FORMAT_NV12:  return V4L2_PIX_FMT_NV12;
    case UVC_FRAME_FORMAT_RGB:   return V4L2_PIX_FMT_RGB24;
    case UVC_FRAME_FORMAT_BGR:   return V4L2_PIX_FMT_BGR24;
    default: return 0;
  }
}

static enum uvc_frame_format uvc_from_fourcc(uint32_t fourcc)
{
  if (fourcc == V4L2_PIX_FMT_YUYV)  return UVC_FRAME_FORMAT_YUYV;
  if (fourcc == V4L2_PIX_FMT_UYVY)  return UVC_FRAME_FORMAT_UYVY;
  if (fourcc == V4L2_PIX_FMT_MJPEG) return UVC_FRAME_FORMAT_MJPEG;
  if (fourcc == V4L2_PIX_FMT_GREY)  return UVC_FRAME_FORMAT_GRAY8;
  if (fourcc == V4L2_PIX_FMT_Y16)   return UVC_FRAME_FORMAT_GRAY16;
  if (fourcc == V4L2_PIX_FMT_NV12)  return UVC_FRAME_FORMAT_NV12;
  if (fourcc == V4L2_PIX_FMT_RGB24) return UVC_FRAME_FORMAT_RGB;
  if (fourcc == V4L2_PIX_FMT_BGR24) return UVC_FRAME_FORMAT_BGR;
  return UVC_FRAME_FORMAT_UNKNOWN;
}

static uint32_t bytes_per_line(uint32_t fourcc, uint32_t width)
{
  if (fourcc == V4L2_PIX_FMT_YUYV || fourcc == V4L2_PIX_FMT_UYVY) return width * 2;
  if (fourcc == V4L2_PIX_FMT_GREY) return width;
  if (fourcc == V4L2_PIX_FMT_Y16)  return width * 2;
  if (fourcc == V4L2_PIX_FMT_RGB24 || fourcc == V4L2_PIX_FMT_BGR24) return width * 3;
  if (fourcc == V4L2_PIX_FMT_NV12) return width;
  return 0;  /* MJPEG and friends are compressed: no meaningful stride */
}

static uint32_t size_image(uint32_t fourcc, uint32_t width, uint32_t height)
{
  uint32_t bpl = bytes_per_line(fourcc, width);
  if (fourcc == V4L2_PIX_FMT_NV12) return width * height * 3 / 2;
  if (bpl) return bpl * height;
  /* Compressed: the real driver reports a worst case. Half of an uncompressed 4:2:2 frame is the
   * convention uvcvideo uses and is generous for any real MJPEG frame. */
  return width * height;
}

/* ---- streaming --------------------------------------------------------------------------- */

static void frame_callback(uvc_frame_t *frame, void *user)
{
  struct v4l2c_device *d = (struct v4l2c_device *)user;
  if (!frame || !frame->data || frame->data_bytes == 0) return;

  pthread_mutex_lock(&d->lock);
  /* Find a buffer the caller has given back to us. If none is free the frame is dropped, which is
   * what a real driver does when the application stops keeping up. */
  struct v4l2c_frame *slot = NULL;
  for (uint32_t i = 0; i < d->buffer_count; ++i) {
    if (d->buffers[i].queued && !d->buffers[i].ready) { slot = &d->buffers[i]; break; }
  }
  if (!slot) { pthread_mutex_unlock(&d->lock); return; }

  if (slot->capacity < frame->data_bytes) {
    void *grown = realloc(slot->data, frame->data_bytes);
    if (!grown) { pthread_mutex_unlock(&d->lock); return; }
    slot->data = grown;
    slot->capacity = frame->data_bytes;
  }
  memcpy(slot->data, frame->data, frame->data_bytes);
  slot->bytesused = frame->data_bytes;
  slot->sequence = d->sequence++;
  gettimeofday(&slot->timestamp, NULL);
  slot->ready = 1;

  pthread_cond_signal(&d->frame_ready);
  pthread_mutex_unlock(&d->lock);
}

/* ---- open / close ------------------------------------------------------------------------ */

/* Returns the N in /dev/videoN, or -1 if the path is not one of ours. */
static int parse_device_index(const char *path)
{
  if (!path) return -1;
  const char *p = strstr(path, "/dev/video");
  if (p != path) return -1;
  const char *digits = path + strlen("/dev/video");
  if (*digits == '\0') return -1;
  for (const char *c = digits; *c; ++c) if (*c < '0' || *c > '9') return -1;
  return atoi(digits);
}

int v4l2c_open(const char *path, int flags, ...)
{
  int index = parse_device_index(path);
  if (index < 0) {
    /* Not a video device path: this is some other file the caller wants. */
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
    set_error("no free device slot", UVC_SUCCESS);
    errno = EMFILE;
    return -1;
  }

  struct v4l2c_device *d = &g_devices[slot];
  memset(d, 0, sizeof(*d));
  pthread_mutex_init(&d->lock, NULL);
  pthread_cond_init(&d->frame_ready, NULL);
  d->index = index;

  uvc_error_t res = uvc_init(&d->ctx, NULL);
  if (res < 0) {
    pthread_mutex_unlock(&g_devices_lock);
    set_error("uvc_init", res);
    errno = ENODEV;
    return -1;
  }

  uvc_device_t **list = NULL;
  res = uvc_get_device_list(d->ctx, &list);
  if (res < 0 || !list) {
    uvc_exit(d->ctx);
    pthread_mutex_unlock(&g_devices_lock);
    set_error("uvc_get_device_list", res);
    errno = ENODEV;
    return -1;
  }
  int count = 0; while (list[count]) ++count;
  if (index >= count) {
    uvc_free_device_list(list, 1);
    uvc_exit(d->ctx);
    pthread_mutex_unlock(&g_devices_lock);
    snprintf(g_last_error, sizeof(g_last_error),
             "%s: no such camera (libuvc enumerated %d)", path, count);
    /* ENOENT, the same errno opening a missing /dev/videoN gives on Linux, so a caller's existing
     * "camera not present" branch is taken rather than some unfamiliar failure. */
    errno = ENOENT;
    return -1;
  }
  d->dev = list[index];
  uvc_ref_device(d->dev);
  uvc_free_device_list(list, 1);

  res = uvc_open(d->dev, &d->handle);
  if (res < 0) {
    uvc_unref_device(d->dev);
    uvc_exit(d->ctx);
    pthread_mutex_unlock(&g_devices_lock);
    set_error("uvc_open", res);
    /* UVC_ERROR_ACCESS means the OS refused the claim, which on macOS is usually the camera
     * privacy permission rather than anything about the device. */
    errno = (res == UVC_ERROR_ACCESS) ? EACCES : EBUSY;
    return -1;
  }

  d->in_use = 1;
  pthread_mutex_unlock(&g_devices_lock);
  set_error("open ok", UVC_SUCCESS);
  return V4L2C_FD_BASE + slot;
}

int v4l2c_close(int fd)
{
  struct v4l2c_device *d = device_for_fd(fd);
  if (!d) return close(fd);

  pthread_mutex_lock(&g_devices_lock);
  if (d->streaming) { uvc_stop_streaming(d->handle); d->streaming = 0; }
  for (uint32_t i = 0; i < V4L2C_MAX_BUFFERS; ++i) free(d->buffers[i].data);
  if (d->handle) uvc_close(d->handle);
  if (d->dev) uvc_unref_device(d->dev);
  if (d->ctx) uvc_exit(d->ctx);
  pthread_mutex_destroy(&d->lock);
  pthread_cond_destroy(&d->frame_ready);
  memset(d, 0, sizeof(*d));
  pthread_mutex_unlock(&g_devices_lock);
  return 0;
}

/* ---- ioctl ------------------------------------------------------------------------------- */

/* Walks the camera's format descriptors. UVC groups frame descriptors under a format descriptor,
 * which is the same shape V4L2 presents through ENUM_FMT plus ENUM_FRAMESIZES. */
static const uvc_format_desc_t *nth_format(struct v4l2c_device *d, uint32_t n)
{
  const uvc_format_desc_t *f = uvc_get_format_descs(d->handle);
  uint32_t i = 0;
  for (; f; f = f->next, ++i) if (i == n) return f;
  return NULL;
}

static uint32_t fourcc_of_format_desc(const uvc_format_desc_t *f)
{
  switch (f->bDescriptorSubtype) {
    case UVC_VS_FORMAT_MJPEG: return V4L2_PIX_FMT_MJPEG;
    case UVC_VS_FORMAT_UNCOMPRESSED: {
      /* guidFormat's first four bytes are the fourcc for the uncompressed formats. */
      if (!memcmp(f->guidFormat, "YUY2", 4)) return V4L2_PIX_FMT_YUYV;
      if (!memcmp(f->guidFormat, "UYVY", 4)) return V4L2_PIX_FMT_UYVY;
      if (!memcmp(f->guidFormat, "NV12", 4)) return V4L2_PIX_FMT_NV12;
      if (!memcmp(f->guidFormat, "Y800", 4) || !memcmp(f->guidFormat, "GREY", 4))
        return V4L2_PIX_FMT_GREY;
      return 0;
    }
    case UVC_VS_FORMAT_FRAME_BASED: return V4L2_PIX_FMT_MJPEG;
    default: return 0;
  }
}

/* Maps a V4L2 control id onto the UVC request it corresponds to. Returns 0 if there is none. */
static int uvc_control_get(struct v4l2c_device *d, uint32_t id, int32_t *out)
{
  int16_t s16; uint16_t u16; uint8_t u8;
  switch (id) {
    case V4L2_CID_BRIGHTNESS:
      if (uvc_get_brightness(d->handle, &s16, UVC_GET_CUR) < 0) return 0;
      *out = s16; return 1;
    case V4L2_CID_CONTRAST:
      if (uvc_get_contrast(d->handle, &u16, UVC_GET_CUR) < 0) return 0;
      *out = u16; return 1;
    case V4L2_CID_SATURATION:
      if (uvc_get_saturation(d->handle, &u16, UVC_GET_CUR) < 0) return 0;
      *out = u16; return 1;
    case V4L2_CID_HUE:
      if (uvc_get_hue(d->handle, &s16, UVC_GET_CUR) < 0) return 0;
      *out = s16; return 1;
    case V4L2_CID_GAMMA:
      if (uvc_get_gamma(d->handle, &u16, UVC_GET_CUR) < 0) return 0;
      *out = u16; return 1;
    case V4L2_CID_SHARPNESS:
      if (uvc_get_sharpness(d->handle, &u16, UVC_GET_CUR) < 0) return 0;
      *out = u16; return 1;
    case V4L2_CID_ZOOM_ABSOLUTE:
      if (uvc_get_zoom_abs(d->handle, &u16, UVC_GET_CUR) < 0) return 0;
      *out = u16; return 1;
    case V4L2_CID_FOCUS_ABSOLUTE:
      if (uvc_get_focus_abs(d->handle, &u16, UVC_GET_CUR) < 0) return 0;
      *out = u16; return 1;
    case V4L2_CID_FOCUS_AUTO:
      if (uvc_get_focus_auto(d->handle, &u8, UVC_GET_CUR) < 0) return 0;
      *out = u8; return 1;
    case V4L2_CID_EXPOSURE_ABSOLUTE: {
      uint32_t u32;
      if (uvc_get_exposure_abs(d->handle, &u32, UVC_GET_CUR) < 0) return 0;
      *out = (int32_t)u32; return 1;
    }
    case V4L2_CID_EXPOSURE_AUTO:
      if (uvc_get_ae_mode(d->handle, &u8, UVC_GET_CUR) < 0) return 0;
      *out = u8; return 1;
    default: return 0;
  }
}

static int uvc_control_set(struct v4l2c_device *d, uint32_t id, int32_t value)
{
  switch (id) {
    case V4L2_CID_BRIGHTNESS: return uvc_set_brightness(d->handle, (int16_t)value) >= 0;
    case V4L2_CID_CONTRAST:   return uvc_set_contrast(d->handle, (uint16_t)value) >= 0;
    case V4L2_CID_SATURATION: return uvc_set_saturation(d->handle, (uint16_t)value) >= 0;
    case V4L2_CID_HUE:        return uvc_set_hue(d->handle, (int16_t)value) >= 0;
    case V4L2_CID_GAMMA:      return uvc_set_gamma(d->handle, (uint16_t)value) >= 0;
    case V4L2_CID_SHARPNESS:  return uvc_set_sharpness(d->handle, (uint16_t)value) >= 0;
    case V4L2_CID_ZOOM_ABSOLUTE:    return uvc_set_zoom_abs(d->handle, (uint16_t)value) >= 0;
    case V4L2_CID_FOCUS_ABSOLUTE:   return uvc_set_focus_abs(d->handle, (uint16_t)value) >= 0;
    case V4L2_CID_FOCUS_AUTO:       return uvc_set_focus_auto(d->handle, (uint8_t)value) >= 0;
    case V4L2_CID_EXPOSURE_ABSOLUTE:return uvc_set_exposure_abs(d->handle, (uint32_t)value) >= 0;
    case V4L2_CID_EXPOSURE_AUTO:    return uvc_set_ae_mode(d->handle, (uint8_t)value) >= 0;
    default: return 0;
  }
}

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
    uvc_device_descriptor_t *desc = NULL;
    if (uvc_get_device_descriptor(d->dev, &desc) == UVC_SUCCESS && desc) {
      snprintf((char *)cap->card, sizeof(cap->card), "%s",
               desc->product ? desc->product : "UVC Camera");
      snprintf((char *)cap->bus_info, sizeof(cap->bus_info), "usb-%04x:%04x",
               desc->idVendor, desc->idProduct);
      uvc_free_device_descriptor(desc);
    } else {
      snprintf((char *)cap->card, sizeof(cap->card), "UVC Camera");
      snprintf((char *)cap->bus_info, sizeof(cap->bus_info), "usb");
    }
    cap->version = 0x00050000;
    /* Streaming only. READWRITE is deliberately not claimed: read() is not implemented, and
     * claiming it would send a caller down a path that cannot work. */
    cap->capabilities = V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_STREAMING;
    cap->device_caps = cap->capabilities;
    return 0;
  }

  case VIDIOC_ENUM_FMT: {
    struct v4l2_fmtdesc *f = arg;
    if (f->type != V4L2_BUF_TYPE_VIDEO_CAPTURE) { errno = EINVAL; return -1; }
    const uvc_format_desc_t *fd_ = nth_format(d, f->index);
    if (!fd_) { errno = EINVAL; return -1; }   /* EINVAL ends enumeration, as on Linux */
    uint32_t fourcc = fourcc_of_format_desc(fd_);
    if (!fourcc) { errno = EINVAL; return -1; }
    f->pixelformat = fourcc;
    f->flags = 0;
    snprintf((char *)f->description, sizeof(f->description), "%c%c%c%c",
             (char)(fourcc & 0xff), (char)((fourcc >> 8) & 0xff),
             (char)((fourcc >> 16) & 0xff), (char)((fourcc >> 24) & 0xff));
    return 0;
  }

  case VIDIOC_ENUM_FRAMESIZES: {
    struct v4l2_frmsizeenum *fs = arg;
    const uvc_format_desc_t *f = uvc_get_format_descs(d->handle);
    for (; f; f = f->next) if (fourcc_of_format_desc(f) == fs->pixel_format) break;
    if (!f) { errno = EINVAL; return -1; }
    const uvc_frame_desc_t *fr = f->frame_descs;
    for (uint32_t i = 0; fr && i < fs->index; ++i) fr = fr->next;
    if (!fr) { errno = EINVAL; return -1; }
    fs->type = V4L2_FRMSIZE_TYPE_DISCRETE;
    fs->discrete.width = fr->wWidth;
    fs->discrete.height = fr->wHeight;
    return 0;
  }

  case VIDIOC_ENUM_FRAMEINTERVALS: {
    struct v4l2_frmivalenum *fi = arg;
    const uvc_format_desc_t *f = uvc_get_format_descs(d->handle);
    for (; f; f = f->next) if (fourcc_of_format_desc(f) == fi->pixel_format) break;
    if (!f) { errno = EINVAL; return -1; }
    const uvc_frame_desc_t *fr = f->frame_descs;
    for (; fr; fr = fr->next) if (fr->wWidth == fi->width && fr->wHeight == fi->height) break;
    if (!fr) { errno = EINVAL; return -1; }
    /* UVC frame intervals are in 100 ns units, so the V4L2 fraction is interval/10,000,000. */
    uint32_t n = 0; const uint32_t *iv = fr->intervals;
    if (iv) { for (; iv[n]; ++n) if (n == fi->index) break; }
    if (!iv || !iv[n] || n != fi->index) { errno = EINVAL; return -1; }
    fi->type = V4L2_FRMIVAL_TYPE_DISCRETE;
    fi->discrete.numerator = iv[n];
    fi->discrete.denominator = 10000000u;
    return 0;
  }

  case VIDIOC_G_FMT: {
    struct v4l2_format *f = arg;
    if (f->type != V4L2_BUF_TYPE_VIDEO_CAPTURE) { errno = EINVAL; return -1; }
    memset(&f->fmt.pix, 0, sizeof(f->fmt.pix));
    f->fmt.pix.width = d->width;
    f->fmt.pix.height = d->height;
    f->fmt.pix.pixelformat = d->pixelformat;
    f->fmt.pix.field = V4L2_FIELD_NONE;
    f->fmt.pix.bytesperline = bytes_per_line(d->pixelformat, d->width);
    f->fmt.pix.sizeimage = size_image(d->pixelformat, d->width, d->height);
    return 0;
  }

  case VIDIOC_S_FMT: {
    struct v4l2_format *f = arg;
    if (f->type != V4L2_BUF_TYPE_VIDEO_CAPTURE) { errno = EINVAL; return -1; }
    enum uvc_frame_format uf = uvc_from_fourcc(f->fmt.pix.pixelformat);
    if (uf == UVC_FRAME_FORMAT_UNKNOWN) { errno = EINVAL; return -1; }
    uint32_t fps = d->fps ? d->fps : 30;
    uvc_error_t res = uvc_get_stream_ctrl_format_size(
        d->handle, &d->ctrl, uf,
        (int)f->fmt.pix.width, (int)f->fmt.pix.height, (int)fps);
    if (res < 0) {
      /* The device cannot do this combination. A real driver adjusts the request to something it
       * can do and reports that back, rather than failing, so the caller's next G_FMT sees the
       * truth. There is nothing to negotiate with here, so the request is refused outright. */
      set_error("uvc_get_stream_ctrl_format_size", res);
      errno = EINVAL;
      return -1;
    }
    d->pixelformat = f->fmt.pix.pixelformat;
    d->width = f->fmt.pix.width;
    d->height = f->fmt.pix.height;
    d->fps = fps;
    f->fmt.pix.field = V4L2_FIELD_NONE;
    f->fmt.pix.bytesperline = bytes_per_line(d->pixelformat, d->width);
    f->fmt.pix.sizeimage = size_image(d->pixelformat, d->width, d->height);
    return 0;
  }

  case VIDIOC_G_PARM: {
    struct v4l2_streamparm *p = arg;
    if (p->type != V4L2_BUF_TYPE_VIDEO_CAPTURE) { errno = EINVAL; return -1; }
    memset(&p->parm.capture, 0, sizeof(p->parm.capture));
    p->parm.capture.capability = V4L2_CAP_TIMEPERFRAME;
    p->parm.capture.timeperframe.numerator = 1;
    p->parm.capture.timeperframe.denominator = d->fps ? d->fps : 30;
    return 0;
  }

  case VIDIOC_S_PARM: {
    struct v4l2_streamparm *p = arg;
    if (p->type != V4L2_BUF_TYPE_VIDEO_CAPTURE) { errno = EINVAL; return -1; }
    uint32_t num = p->parm.capture.timeperframe.numerator;
    uint32_t den = p->parm.capture.timeperframe.denominator;
    if (num && den) d->fps = den / num;
    p->parm.capture.capability = V4L2_CAP_TIMEPERFRAME;
    /* Re-negotiate at the new rate if a format has already been chosen, so STREAMON uses it. */
    if (d->pixelformat && d->width && d->height) {
      enum uvc_frame_format uf = uvc_from_fourcc(d->pixelformat);
      uvc_get_stream_ctrl_format_size(d->handle, &d->ctrl, uf,
                                      (int)d->width, (int)d->height, (int)d->fps);
    }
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
    uint32_t sz = size_image(d->pixelformat, d->width, d->height);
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
    /* Wait for the callback thread to fill one. A real driver blocks here unless O_NONBLOCK was
     * given; the timeout keeps a caller from hanging forever on a camera that has stopped sending,
     * and reports EAGAIN, which is the errno a non-blocking V4L2 device returns when none is ready. */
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
    got->queued = 0;    /* now owned by the caller until it QBUFs it again */
    b->index = got_index;
    b->bytesused = (uint32_t)got->bytesused;
    b->timestamp = got->timestamp;
    b->sequence = got->sequence;
    b->field = V4L2_FIELD_NONE;
    b->flags = V4L2_BUF_FLAG_MAPPED | V4L2_BUF_FLAG_DONE;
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
    uvc_error_t res = uvc_start_streaming(d->handle, &d->ctrl, frame_callback, d, 0);
    if (res < 0) { set_error("uvc_start_streaming", res); errno = EIO; return -1; }
    d->streaming = 1;
    return 0;
  }

  case VIDIOC_STREAMOFF: {
    if (!d->streaming) return 0;
    uvc_stop_streaming(d->handle);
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
    /* UVC has no cropping. The whole frame is reported as the bounds and the default, and S_CROP
     * below accepts only that rectangle, so a caller that resets cropping succeeds and one that
     * asks for a real crop is told no. */
    c->bounds.left = c->bounds.top = 0;
    c->bounds.width = d->width;
    c->bounds.height = d->height;
    c->defrect = c->bounds;
    c->pixelaspect.numerator = 1;
    c->pixelaspect.denominator = 1;
    return 0;
  }

  case VIDIOC_G_CROP: {
    struct v4l2_crop *c = arg;
    if (c->type != V4L2_BUF_TYPE_VIDEO_CAPTURE) { errno = EINVAL; return -1; }
    c->c.left = c->c.top = 0;
    c->c.width = d->width;
    c->c.height = d->height;
    return 0;
  }

  case VIDIOC_S_CROP: {
    struct v4l2_crop *c = arg;
    if (c->type != V4L2_BUF_TYPE_VIDEO_CAPTURE) { errno = EINVAL; return -1; }
    if (c->c.left == 0 && c->c.top == 0 &&
        c->c.width == d->width && c->c.height == d->height) return 0;
    errno = EINVAL;   /* anything other than the full frame is not available */
    return -1;
  }

  case VIDIOC_QUERYCTRL: {
    struct v4l2_queryctrl *q = arg;
    int32_t cur;

    /* V4L2_CTRL_FLAG_NEXT_CTRL means "the first control whose id is greater than this one", which is
     * how a caller walks the control list without knowing the ids. The supported ids are stepped
     * through in ascending order and the first usable one above the given id is reported; when
     * there is none, EINVAL ends the walk, as on Linux. */
    if (q->id & V4L2_CTRL_FLAG_NEXT_CTRL) {
      static const uint32_t known[] = {
        V4L2_CID_BRIGHTNESS, V4L2_CID_CONTRAST, V4L2_CID_SATURATION, V4L2_CID_HUE,
        V4L2_CID_GAMMA, V4L2_CID_SHARPNESS,
        V4L2_CID_EXPOSURE_AUTO, V4L2_CID_EXPOSURE_ABSOLUTE,
        V4L2_CID_FOCUS_ABSOLUTE, V4L2_CID_FOCUS_AUTO, V4L2_CID_ZOOM_ABSOLUTE
      };
      uint32_t after = q->id & ~V4L2_CTRL_FLAG_NEXT_CTRL;
      uint32_t best = 0;
      for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); ++i) {
        if (known[i] <= after) continue;
        if (!uvc_control_get(d, known[i], &cur)) continue;   /* camera does not offer it */
        if (!best || known[i] < best) best = known[i];
      }
      if (!best) { errno = EINVAL; return -1; }
      q->id = best;
    }

    if (!uvc_control_get(d, q->id, &cur)) {
      /* Reported as present-but-disabled rather than absent, which is how V4L2 expects a driver to
       * describe a control it knows of and cannot offer. */
      q->flags = V4L2_CTRL_FLAG_DISABLED;
      errno = EINVAL;
      return -1;
    }
    q->type = (q->id == V4L2_CID_FOCUS_AUTO) ? V4L2_CTRL_TYPE_BOOLEAN : V4L2_CTRL_TYPE_INTEGER;
    snprintf((char *)q->name, sizeof(q->name), "uvc control 0x%08x", q->id);
    /* UVC exposes per-control min/max/res through GET_MIN/GET_MAX, but libuvc's typed getters do
     * not take a request code for all of them, so a conservative range is reported and the device
     * clamps. Values outside it are refused by the camera, not silently accepted. */
    q->minimum = 0;
    q->maximum = (q->id == V4L2_CID_FOCUS_AUTO) ? 1 : 65535;
    q->step = 1;
    q->default_value = cur;
    q->flags = 0;
    return 0;
  }

  case VIDIOC_G_CTRL: {
    struct v4l2_control *c = arg;
    int32_t v;
    if (!uvc_control_get(d, c->id, &v)) { errno = EINVAL; return -1; }
    c->value = v;
    return 0;
  }

  case VIDIOC_S_CTRL: {
    struct v4l2_control *c = arg;
    if (!uvc_control_set(d, c->id, c->value)) { errno = EINVAL; return -1; }
    return 0;
  }

  case VIDIOC_QUERYMENU: {
    /* Menu controls enumerate their named choices through this. None of the UVC controls mapped here
     * is a menu type -- they are integers and one boolean -- so there is never an entry to return.
     * EINVAL is the correct answer and is what ends a caller's enumeration loop; claiming an entry
     * would put a name in a control list that cannot be selected. */
    errno = EINVAL;
    return -1;
  }

  case VIDIOC_G_EXT_CTRLS: {
    struct v4l2_ext_controls *e = arg;
    for (uint32_t i = 0; i < e->count; ++i) {
      int32_t v;
      if (!uvc_control_get(d, e->controls[i].id, &v)) { e->error_idx = i; errno = EINVAL; return -1; }
      e->controls[i].value = v;
    }
    return 0;
  }

  case VIDIOC_S_EXT_CTRLS: {
    struct v4l2_ext_controls *e = arg;
    for (uint32_t i = 0; i < e->count; ++i) {
      if (!uvc_control_set(d, e->controls[i].id, e->controls[i].value)) {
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

/* ---- mmap -------------------------------------------------------------------------------- */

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
  /* If this is one of our buffers it is freed by REQBUFS(0) or close(), not here. */
  for (int i = 0; i < V4L2C_MAX_DEVICES; ++i) {
    if (!g_devices[i].in_use) continue;
    for (uint32_t b = 0; b < g_devices[i].buffer_count; ++b)
      if (g_devices[i].buffers[b].data == addr) return 0;
  }
  return munmap(addr, length);
}

int v4l2c_select(int nfds, void *readfds, void *writefds, void *exceptfds, void *timeout)
{
  /* A caller typically selects on the camera fd before DQBUF. Our descriptor is not a real one, so
   * it cannot be waited on: report it readable at once and let DQBUF do the blocking, which it does
   * on a condition variable with its own timeout. */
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
