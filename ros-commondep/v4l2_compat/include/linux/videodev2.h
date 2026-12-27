/* linux/videodev2.h -- the subset of the V4L2 UAPI that this tree's camera nodes use, for macOS.
 *
 * macOS has no V4L2: no videodev2.h, no /dev/video*, no VIDIOC ioctls. This header provides the
 * types and constants, and v4l2_compat/syscall_shim.h redirects the handful of syscalls the nodes
 * make onto an implementation backed by libuvc. libuvc is the deliberate choice over AVFoundation:
 * USB Video Class is the protocol V4L2's uvcvideo driver speaks to these cameras in the first place,
 * so format descriptors, frame intervals and unit controls map across directly rather than being
 * reconstructed from a higher-level capture API -- and it runs over libusb, so enumeration and the
 * error paths are exercisable on a machine with no camera attached.
 *
 * Layouts follow the Linux UAPI so the semantics the callers rely on hold, but nothing here is
 * read or written by a kernel: it is all consumed in-process by the shim, so this is a working
 * subset and not an ABI-compatible copy. Fields the nodes never touch are omitted. Keep additions
 * in step with the real header's field order.
 */
#ifndef V4L2_COMPAT_LINUX_VIDEODEV2_H
#define V4L2_COMPAT_LINUX_VIDEODEV2_H

#ifdef __linux__
#error "v4l2_compat is for platforms without V4L2; on Linux the real linux/videodev2.h must be used"
#endif

#include <stdint.h>
#include <sys/time.h>

#ifdef __cplusplus
extern "C" {
#endif

#define v4l2_fourcc(a, b, c, d) \
  ((uint32_t)(a) | ((uint32_t)(b) << 8) | ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))

/* Pixel formats. Only the ones this tree's nodes name are defined; the fourcc values are the real
 * ones, because they travel in messages and are compared against values from elsewhere. */
#define V4L2_PIX_FMT_GREY   v4l2_fourcc('G', 'R', 'E', 'Y')
#define V4L2_PIX_FMT_Y10    v4l2_fourcc('Y', '1', '0', ' ')
#define V4L2_PIX_FMT_Y16    v4l2_fourcc('Y', '1', '6', ' ')
#define V4L2_PIX_FMT_YUYV   v4l2_fourcc('Y', 'U', 'Y', 'V')
#define V4L2_PIX_FMT_UYVY   v4l2_fourcc('U', 'Y', 'V', 'Y')
#define V4L2_PIX_FMT_M420   v4l2_fourcc('M', '4', '2', '0')
#define V4L2_PIX_FMT_MJPEG  v4l2_fourcc('M', 'J', 'P', 'G')
#define V4L2_PIX_FMT_RGB332 v4l2_fourcc('R', 'G', 'B', '1')
#define V4L2_PIX_FMT_RGB24  v4l2_fourcc('R', 'G', 'B', '3')
#define V4L2_PIX_FMT_BGR24  v4l2_fourcc('B', 'G', 'R', '3')
#define V4L2_PIX_FMT_NV12   v4l2_fourcc('N', 'V', '1', '2')
#define V4L2_PIX_FMT_YVU420 v4l2_fourcc('Y', 'V', '1', '2')

enum v4l2_buf_type {
  V4L2_BUF_TYPE_VIDEO_CAPTURE = 1,
  V4L2_BUF_TYPE_VIDEO_OUTPUT  = 2
};

enum v4l2_field {
  V4L2_FIELD_ANY  = 0,
  V4L2_FIELD_NONE = 1
};

enum v4l2_memory {
  V4L2_MEMORY_MMAP    = 1,
  V4L2_MEMORY_USERPTR = 2
};

enum v4l2_frmsizetypes {
  V4L2_FRMSIZE_TYPE_DISCRETE   = 1,
  V4L2_FRMSIZE_TYPE_CONTINUOUS = 2,
  V4L2_FRMSIZE_TYPE_STEPWISE   = 3
};

enum v4l2_frmivaltypes {
  V4L2_FRMIVAL_TYPE_DISCRETE   = 1,
  V4L2_FRMIVAL_TYPE_CONTINUOUS = 2,
  V4L2_FRMIVAL_TYPE_STEPWISE   = 3
};

enum v4l2_ctrl_type {
  V4L2_CTRL_TYPE_INTEGER = 1,
  V4L2_CTRL_TYPE_BOOLEAN = 2,
  V4L2_CTRL_TYPE_MENU    = 3,
  V4L2_CTRL_TYPE_BUTTON  = 4
};

/* Capabilities. */
#define V4L2_CAP_VIDEO_CAPTURE 0x00000001
#define V4L2_CAP_READWRITE     0x01000000
#define V4L2_CAP_STREAMING     0x04000000
#define V4L2_CAP_TIMEPERFRAME  0x1000

#define V4L2_CTRL_FLAG_DISABLED  0x0001
#define V4L2_CTRL_FLAG_GRABBED   0x0002
#define V4L2_CTRL_FLAG_READ_ONLY 0x0004
#define V4L2_CTRL_FLAG_INACTIVE  0x0010
#define V4L2_CTRL_FLAG_SLIDER    0x0020
#define V4L2_CTRL_FLAG_WRITE_ONLY 0x0040
/* Set in a QUERYCTRL id to mean "the first control with an id greater than this one", which is how a
 * caller walks the control list without knowing the ids in advance. */
#define V4L2_CTRL_FLAG_NEXT_CTRL 0x80000000

/* Control IDs. Only those named in this tree; values are the real ones. */
#define V4L2_CTRL_CLASS_USER 0x00980000
#define V4L2_CID_BASE        (V4L2_CTRL_CLASS_USER | 0x900)
#define V4L2_CID_BRIGHTNESS  (V4L2_CID_BASE + 0)
#define V4L2_CID_CONTRAST    (V4L2_CID_BASE + 1)
#define V4L2_CID_SATURATION  (V4L2_CID_BASE + 2)
#define V4L2_CID_HUE         (V4L2_CID_BASE + 3)
#define V4L2_CID_GAMMA       (V4L2_CID_BASE + 16)
#define V4L2_CID_GAIN        (V4L2_CID_BASE + 19)
#define V4L2_CID_SHARPNESS   (V4L2_CID_BASE + 27)
#define V4L2_CID_CAMERA_CLASS_BASE 0x009a0000
#define V4L2_CID_EXPOSURE_AUTO     (V4L2_CID_CAMERA_CLASS_BASE + 1)
#define V4L2_CID_EXPOSURE_ABSOLUTE (V4L2_CID_CAMERA_CLASS_BASE + 2)
#define V4L2_CID_FOCUS_ABSOLUTE    (V4L2_CID_CAMERA_CLASS_BASE + 10)
#define V4L2_CID_FOCUS_RELATIVE    (V4L2_CID_CAMERA_CLASS_BASE + 11)
#define V4L2_CID_FOCUS_AUTO        (V4L2_CID_CAMERA_CLASS_BASE + 12)
#define V4L2_CID_ZOOM_ABSOLUTE     (V4L2_CID_CAMERA_CLASS_BASE + 13)

struct v4l2_capability {
  uint8_t  driver[16];
  uint8_t  card[32];
  uint8_t  bus_info[32];
  uint32_t version;
  uint32_t capabilities;
  uint32_t device_caps;
  uint32_t reserved[3];
};

struct v4l2_pix_format {
  uint32_t width;
  uint32_t height;
  uint32_t pixelformat;
  uint32_t field;
  uint32_t bytesperline;
  uint32_t sizeimage;
  uint32_t colorspace;
  uint32_t priv;
};

struct v4l2_format {
  uint32_t type;
  union {
    struct v4l2_pix_format pix;
    uint8_t raw_data[200];
  } fmt;
};

struct v4l2_fmtdesc {
  uint32_t index;
  uint32_t type;
  uint32_t flags;
  uint8_t  description[32];
  uint32_t pixelformat;
  uint32_t reserved[4];
};

struct v4l2_frmsize_discrete { uint32_t width; uint32_t height; };
struct v4l2_frmsize_stepwise {
  uint32_t min_width, max_width, step_width;
  uint32_t min_height, max_height, step_height;
};

struct v4l2_frmsizeenum {
  uint32_t index;
  uint32_t pixel_format;
  uint32_t type;
  union {
    struct v4l2_frmsize_discrete discrete;
    struct v4l2_frmsize_stepwise stepwise;
  };
  uint32_t reserved[2];
};

struct v4l2_fract { uint32_t numerator; uint32_t denominator; };

struct v4l2_frmival_stepwise {
  struct v4l2_fract min, max, step;
};

struct v4l2_frmivalenum {
  uint32_t index;
  uint32_t pixel_format;
  uint32_t width;
  uint32_t height;
  uint32_t type;
  union {
    struct v4l2_fract discrete;
    struct v4l2_frmival_stepwise stepwise;
  };
  uint32_t reserved[2];
};

struct v4l2_captureparm {
  uint32_t capability;
  uint32_t capturemode;
  struct v4l2_fract timeperframe;
  uint32_t extendedmode;
  uint32_t readbuffers;
  uint32_t reserved[4];
};

struct v4l2_streamparm {
  uint32_t type;
  union {
    struct v4l2_captureparm capture;
    uint8_t raw_data[200];
  } parm;
};

struct v4l2_requestbuffers {
  uint32_t count;
  uint32_t type;
  uint32_t memory;
  uint32_t reserved[2];
};

struct v4l2_buffer {
  uint32_t index;
  uint32_t type;
  uint32_t bytesused;
  uint32_t flags;
  uint32_t field;
  struct timeval timestamp;
  struct { uint32_t type; uint32_t flags; uint8_t frames; uint8_t reserved[9]; } timecode;
  uint32_t sequence;
  uint32_t memory;
  union { uint32_t offset; unsigned long userptr; } m;
  uint32_t length;
  uint32_t reserved2;
  uint32_t reserved;
};

#define V4L2_BUF_FLAG_MAPPED    0x00000001
#define V4L2_BUF_FLAG_QUEUED    0x00000002
#define V4L2_BUF_FLAG_DONE      0x00000004
/* Which clock a buffer's timestamp came from. v4l2_camera reads these to decide whether it may
 * treat the timestamp as a monotonic clock, so the values are the real UAPI ones and the shim
 * reports honestly: frames are stamped from CLOCK_MONOTONIC, which is what uvcvideo does, so
 * MONOTONIC is set rather than UNKNOWN. */
#define V4L2_BUF_FLAG_TIMESTAMP_MASK      0x0000e000
#define V4L2_BUF_FLAG_TIMESTAMP_UNKNOWN   0x00000000
#define V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC 0x00002000
#define V4L2_BUF_FLAG_TIMESTAMP_COPY      0x00004000

struct v4l2_rect { int32_t left; int32_t top; uint32_t width; uint32_t height; };

struct v4l2_cropcap {
  uint32_t type;
  struct v4l2_rect bounds;
  struct v4l2_rect defrect;
  struct v4l2_fract pixelaspect;
};

struct v4l2_crop {
  uint32_t type;
  struct v4l2_rect c;
};

struct v4l2_queryctrl {
  uint32_t id;
  uint32_t type;
  uint8_t  name[32];
  int32_t  minimum;
  int32_t  maximum;
  int32_t  step;
  int32_t  default_value;
  uint32_t flags;
  uint32_t reserved[2];
};

struct v4l2_control { uint32_t id; int32_t value; };

struct v4l2_querymenu {
  uint32_t id;
  uint32_t index;
  union {
    uint8_t name[32];
    int64_t value;
  };
  uint32_t reserved;
} __attribute__((packed));

struct v4l2_ext_control {
  uint32_t id;
  uint32_t size;
  uint32_t reserved2[1];
  union {
    int32_t value;
    int64_t value64;
    char *string;
  };
} __attribute__((packed));

struct v4l2_ext_controls {
  union { uint32_t ctrl_class; uint32_t which; };
  uint32_t count;
  uint32_t error_idx;
  uint32_t reserved[2];
  struct v4l2_ext_control *controls;
};

/* ioctl request numbers. The real header builds these with _IOWR and the 'V' magic; the same
 * encoding is used here so a value never silently matches a different request. */
#include <sys/ioctl.h>

#define VIDIOC_QUERYCAP            _IOR('V',  0, struct v4l2_capability)
#define VIDIOC_ENUM_FMT            _IOWR('V', 2, struct v4l2_fmtdesc)
#define VIDIOC_G_FMT               _IOWR('V', 4, struct v4l2_format)
#define VIDIOC_S_FMT               _IOWR('V', 5, struct v4l2_format)
#define VIDIOC_REQBUFS             _IOWR('V', 8, struct v4l2_requestbuffers)
#define VIDIOC_QUERYBUF            _IOWR('V', 9, struct v4l2_buffer)
#define VIDIOC_QBUF                _IOWR('V', 15, struct v4l2_buffer)
#define VIDIOC_DQBUF               _IOWR('V', 17, struct v4l2_buffer)
#define VIDIOC_STREAMON            _IOW('V', 18, int)
#define VIDIOC_STREAMOFF           _IOW('V', 19, int)
#define VIDIOC_G_PARM              _IOWR('V', 21, struct v4l2_streamparm)
#define VIDIOC_S_PARM              _IOWR('V', 22, struct v4l2_streamparm)
#define VIDIOC_QUERYCTRL           _IOWR('V', 36, struct v4l2_queryctrl)
#define VIDIOC_QUERYMENU           _IOWR('V', 37, struct v4l2_querymenu)
#define VIDIOC_G_CTRL              _IOWR('V', 27, struct v4l2_control)
#define VIDIOC_S_CTRL              _IOWR('V', 28, struct v4l2_control)
#define VIDIOC_CROPCAP             _IOWR('V', 58, struct v4l2_cropcap)
#define VIDIOC_G_CROP              _IOWR('V', 59, struct v4l2_crop)
#define VIDIOC_S_CROP              _IOW('V', 60, struct v4l2_crop)
#define VIDIOC_S_EXT_CTRLS         _IOWR('V', 72, struct v4l2_ext_controls)
#define VIDIOC_G_EXT_CTRLS         _IOWR('V', 71, struct v4l2_ext_controls)
#define VIDIOC_ENUM_FRAMESIZES     _IOWR('V', 74, struct v4l2_frmsizeenum)
#define VIDIOC_ENUM_FRAMEINTERVALS _IOWR('V', 75, struct v4l2_frmivalenum)

#ifdef __cplusplus
}
#endif

#endif /* V4L2_COMPAT_LINUX_VIDEODEV2_H */
