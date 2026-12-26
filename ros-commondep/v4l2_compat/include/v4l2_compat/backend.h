/* The camera operations the ioctl dispatch in shim.c needs, with the platform capture API behind it.
 *
 * This split exists because the first implementation used libuvc and could not work. libuvc
 * enumerates a UVC camera on macOS perfectly well and can never open one: the system's own UVC
 * driver claims every video interface, libusb_claim_interface() fails with LIBUSB_ERROR_ACCESS, and
 * libusb_detach_kernel_driver() -- the call that makes this work on Linux against uvcvideo -- fails
 * with ACCESS as well. There is no userspace way to take the device from the system driver. The
 * reasoning that led there (UVC is the protocol uvcvideo itself speaks, so the mapping is direct)
 * was sound in the abstract and beside the point in fact.
 *
 * AVFoundation is the backend that works, verified against a Logitech C525 whose interfaces libusb
 * could not claim: 64 frames in 3 s at 1920x1080. It also reaches the built-in and Continuity
 * cameras, which are not USB devices at all and so were never within libuvc's reach.
 *
 * Keeping this interface in C lets shim.c stay C and confines Objective-C++ to backend_avf.mm.
 */
#ifndef V4L2_COMPAT_BACKEND_H
#define V4L2_COMPAT_BACKEND_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct v4l2c_backend_device v4l2c_backend_device;

/* Called on the capture thread for each frame, with one plane's worth of packed pixels. */
typedef void (*v4l2c_frame_fn)(const void *data, size_t bytes, void *user);

/* 0 on success. On failure, writes a sentence into err and returns one of the V4L2C_BE_* codes. */
#define V4L2C_BE_OK        0
#define V4L2C_BE_NODEV    -1   /* no camera at that index */
#define V4L2C_BE_ACCESS   -2   /* refused: on macOS, the camera privacy permission */
#define V4L2C_BE_BUSY     -3   /* another process holds it */
#define V4L2C_BE_INVAL    -4   /* the request itself does not make sense for this device */
#define V4L2C_BE_IO       -5   /* the device was there and the operation failed anyway */

int  v4l2c_be_open(int index, v4l2c_backend_device **out, char *err, size_t err_len);
void v4l2c_be_close(v4l2c_backend_device *dev);

/* Fills card with a human-readable model name and bus with a transport description. */
void v4l2c_be_describe(v4l2c_backend_device *dev, char *card, size_t card_len,
                       char *bus, size_t bus_len);

/* Enumerators: V4L2C_BE_INVAL when index is past the end, which is how a V4L2 enumeration stops. */
int v4l2c_be_enum_format(v4l2c_backend_device *dev, uint32_t index, uint32_t *fourcc);
int v4l2c_be_enum_framesize(v4l2c_backend_device *dev, uint32_t fourcc, uint32_t index,
                            uint32_t *width, uint32_t *height);
int v4l2c_be_enum_frameinterval(v4l2c_backend_device *dev, uint32_t fourcc,
                                uint32_t width, uint32_t height, uint32_t index,
                                uint32_t *numerator, uint32_t *denominator);

/* Selects a format. Must be called before start(). */
int v4l2c_be_set_format(v4l2c_backend_device *dev, uint32_t fourcc,
                        uint32_t width, uint32_t height, uint32_t fps);
/* Reports what is currently selected, including after the device adjusted the request. */
void v4l2c_be_get_format(v4l2c_backend_device *dev, uint32_t *fourcc,
                         uint32_t *width, uint32_t *height, uint32_t *fps);

int v4l2c_be_start(v4l2c_backend_device *dev, v4l2c_frame_fn cb, void *user);
int v4l2c_be_stop(v4l2c_backend_device *dev);

/* Controls, by V4L2 CID. V4L2C_BE_INVAL if this device does not offer that one. */
int v4l2c_be_get_ctrl(v4l2c_backend_device *dev, uint32_t cid, int32_t *value);
int v4l2c_be_set_ctrl(v4l2c_backend_device *dev, uint32_t cid, int32_t value);
int v4l2c_be_ctrl_range(v4l2c_backend_device *dev, uint32_t cid,
                        int32_t *min, int32_t *max, int32_t *step, int32_t *def);

#ifdef __cplusplus
}
#endif

#endif /* V4L2_COMPAT_BACKEND_H */
