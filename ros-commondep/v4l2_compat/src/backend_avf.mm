// AVFoundation implementation of the camera backend. See backend.h for why this and not libuvc.

#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>

#include <pthread.h>
#include <string.h>

#include "v4l2_compat/backend.h"
#include "linux/videodev2.h"

namespace {

// V4L2 fourcc <-> CoreVideo pixel format. Only formats with both a CoreVideo type and a V4L2 fourcc
// appear here; anything else is left out rather than approximated, so a caller asking for one is
// told no instead of being handed different pixels than it asked for.
struct FormatPair { uint32_t v4l2; OSType cv; };
const FormatPair kFormats[] = {
  {V4L2_PIX_FMT_YUYV, kCVPixelFormatType_422YpCbCr8_yuvs},   // 'yuvs'
  {V4L2_PIX_FMT_UYVY, kCVPixelFormatType_422YpCbCr8},        // '2vuy'
  {V4L2_PIX_FMT_NV12, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange},   // '420v'
  {V4L2_PIX_FMT_BGR24, kCVPixelFormatType_24BGR},
  {V4L2_PIX_FMT_RGB24, kCVPixelFormatType_24RGB},
};

OSType cvFromV4l2(uint32_t f)
{
  for (const auto & p : kFormats) if (p.v4l2 == f) return p.cv;
  return 0;
}

uint32_t v4l2FromCv(OSType f)
{
  for (const auto & p : kFormats) if (p.cv == f) return p.v4l2;
  return 0;
}

}  // namespace

// Receives frames on AVFoundation's delegate queue and forwards them to the C callback.
@interface V4l2CompatSink : NSObject <AVCaptureVideoDataOutputSampleBufferDelegate>
@property (nonatomic, assign) v4l2c_frame_fn cb;
@property (nonatomic, assign) void * user;
@end

@implementation V4l2CompatSink
- (void)captureOutput:(AVCaptureOutput *)output
    didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer
           fromConnection:(AVCaptureConnection *)connection
{
  if (self.cb == nullptr) return;
  CVImageBufferRef px = CMSampleBufferGetImageBuffer(sampleBuffer);
  if (px == nullptr) return;

  CVPixelBufferLockBaseAddress(px, kCVPixelBufferLock_ReadOnly);
  const size_t planes = CVPixelBufferGetPlaneCount(px);
  if (planes == 0) {
    // Packed format: one buffer, and the row stride may exceed width*bpp, so the rows are handed
    // over as they lie. The caller sizes its buffer from the same stride via VIDIOC_G_FMT.
    const void * base = CVPixelBufferGetBaseAddress(px);
    const size_t bytes = CVPixelBufferGetBytesPerRow(px) * CVPixelBufferGetHeight(px);
    if (base != nullptr && bytes > 0) self.cb(base, bytes, self.user);
  } else {
    // Planar (NV12): the planes are not guaranteed to be contiguous, so they are copied into one
    // buffer in plane order, which is what a V4L2 caller expects to receive for NV12.
    size_t total = 0;
    for (size_t i = 0; i < planes; ++i) {
      total += CVPixelBufferGetBytesPerRowOfPlane(px, i) * CVPixelBufferGetHeightOfPlane(px, i);
    }
    void * flat = malloc(total);
    if (flat != nullptr) {
      size_t off = 0;
      for (size_t i = 0; i < planes; ++i) {
        const size_t n = CVPixelBufferGetBytesPerRowOfPlane(px, i) *
                         CVPixelBufferGetHeightOfPlane(px, i);
        memcpy(static_cast<uint8_t *>(flat) + off, CVPixelBufferGetBaseAddressOfPlane(px, i), n);
        off += n;
      }
      self.cb(flat, total, self.user);
      free(flat);
    }
  }
  CVPixelBufferUnlockBaseAddress(px, kCVPixelBufferLock_ReadOnly);
}
@end

struct v4l2c_backend_device {
  AVCaptureDevice * device = nil;
  AVCaptureSession * session = nil;
  AVCaptureDeviceInput * input = nil;
  AVCaptureVideoDataOutput * output = nil;
  V4l2CompatSink * sink = nil;
  dispatch_queue_t queue = nullptr;

  uint32_t fourcc = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t fps = 0;
  bool running = false;
};

static NSArray<AVCaptureDevice *> * discoverDevices()
{
  NSMutableArray<AVCaptureDeviceType> * types = [NSMutableArray array];
  [types addObject:AVCaptureDeviceTypeBuiltInWideAngleCamera];
  if (@available(macOS 14.0, *)) {
    [types addObject:AVCaptureDeviceTypeExternal];
    [types addObject:AVCaptureDeviceTypeContinuityCamera];
  } else {
    // AVCaptureDeviceTypeExternalUnknown is how an external camera was spelled before macOS 14.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    [types addObject:AVCaptureDeviceTypeExternalUnknown];
#pragma clang diagnostic pop
  }
  AVCaptureDeviceDiscoverySession * s =
    [AVCaptureDeviceDiscoverySession discoverySessionWithDeviceTypes:types
                                                          mediaType:AVMediaTypeVideo
                                                           position:AVCaptureDevicePositionUnspecified];
  return s.devices;
}

int v4l2c_be_open(int index, v4l2c_backend_device ** out, char * err, size_t err_len)
{
  @autoreleasepool {
    // Checked before opening, because a denied or undetermined authorization is the one failure a
    // user can actually act on, and it is worth saying so rather than reporting a generic error.
    const AVAuthorizationStatus auth =
      [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeVideo];
    if (auth == AVAuthorizationStatusDenied || auth == AVAuthorizationStatusRestricted) {
      snprintf(err, err_len,
               "camera access is denied for this process; grant it in System Settings > Privacy & "
               "Security > Camera");
      return V4L2C_BE_ACCESS;
    }

    NSArray<AVCaptureDevice *> * devices = discoverDevices();
    if (index < 0 || (NSUInteger)index >= devices.count) {
      snprintf(err, err_len, "no camera at index %d (AVFoundation found %lu)",
               index, (unsigned long)devices.count);
      return V4L2C_BE_NODEV;
    }

    auto * dev = new v4l2c_backend_device();
    dev->device = devices[(NSUInteger)index];

    NSError * nserr = nil;
    dev->input = [AVCaptureDeviceInput deviceInputWithDevice:dev->device error:&nserr];
    if (dev->input == nil) {
      snprintf(err, err_len, "could not open camera: %s",
               nserr.localizedDescription.UTF8String ?: "unknown error");
      delete dev;
      // A device that exists but will not open is almost always held by something else.
      return V4L2C_BE_BUSY;
    }

    dev->session = [[AVCaptureSession alloc] init];
    [dev->session beginConfiguration];
    if (![dev->session canAddInput:dev->input]) {
      [dev->session commitConfiguration];
      snprintf(err, err_len, "capture session refused the camera as an input");
      delete dev;
      return V4L2C_BE_IO;
    }
    [dev->session addInput:dev->input];

    dev->output = [[AVCaptureVideoDataOutput alloc] init];
    // Late frames are dropped rather than queued. A V4L2 caller reads frames at its own pace and a
    // growing backlog would hand it stale ones, which is worse than missing some.
    dev->output.alwaysDiscardsLateVideoFrames = YES;
    if (![dev->session canAddOutput:dev->output]) {
      [dev->session commitConfiguration];
      snprintf(err, err_len, "capture session refused a video data output");
      delete dev;
      return V4L2C_BE_IO;
    }
    [dev->session addOutput:dev->output];
    [dev->session commitConfiguration];

    dev->queue = dispatch_queue_create("v4l2_compat.capture", DISPATCH_QUEUE_SERIAL);
    dev->sink = [[V4l2CompatSink alloc] init];

    // A starting format, so VIDIOC_G_FMT answers sensibly before anything sets one.
    CMVideoDimensions d = CMVideoFormatDescriptionGetDimensions(
      dev->device.activeFormat.formatDescription);
    dev->width = (uint32_t)d.width;
    dev->height = (uint32_t)d.height;
    dev->fourcc = V4L2_PIX_FMT_YUYV;
    dev->fps = 30;

    *out = dev;
    snprintf(err, err_len, "ok");
    return V4L2C_BE_OK;
  }
}

void v4l2c_be_close(v4l2c_backend_device * dev)
{
  if (dev == nullptr) return;
  @autoreleasepool {
    if (dev->running) {
      [dev->session stopRunning];
      dev->running = false;
    }
    [dev->output setSampleBufferDelegate:nil queue:nullptr];
    dev->sink = nil;
    dev->output = nil;
    dev->input = nil;
    dev->session = nil;
    dev->device = nil;
    dev->queue = nullptr;
  }
  delete dev;
}

void v4l2c_be_describe(v4l2c_backend_device * dev, char * card, size_t card_len,
                       char * bus, size_t bus_len)
{
  @autoreleasepool {
    snprintf(card, card_len, "%s", dev->device.localizedName.UTF8String ?: "camera");
    const uint32_t t = (uint32_t)dev->device.transportType;
    // transportType is a four-character code: 'usb ', 'bltn' for built-in, and so on.
    const char c[5] = {char(t >> 24), char(t >> 16), char(t >> 8), char(t), 0};
    snprintf(bus, bus_len, "avfoundation-%s", c[0] ? c : "unknown");
  }
}

int v4l2c_be_enum_format(v4l2c_backend_device * dev, uint32_t index, uint32_t * fourcc)
{
  @autoreleasepool {
    // The formats the output can deliver, which is what matters to a caller: AVFoundation converts
    // between the device's native format and these, so offering the device's own list would under-
    // report what can actually be produced.
    NSArray<NSNumber *> * avail = dev->output.availableVideoCVPixelFormatTypes;
    uint32_t seen = 0;
    for (NSNumber * n in avail) {
      const uint32_t f = v4l2FromCv((OSType)n.unsignedIntValue);
      if (f == 0) continue;            // no V4L2 spelling for it
      if (seen == index) { *fourcc = f; return V4L2C_BE_OK; }
      ++seen;
    }
    return V4L2C_BE_INVAL;
  }
}

int v4l2c_be_enum_framesize(v4l2c_backend_device * dev, uint32_t fourcc, uint32_t index,
                            uint32_t * width, uint32_t * height)
{
  @autoreleasepool {
    if (cvFromV4l2(fourcc) == 0) return V4L2C_BE_INVAL;
    // Sizes come from the device's own formats. Duplicates are skipped, because several formats
    // often share a resolution and a caller enumerating sizes expects each once.
    NSMutableArray<NSString *> * seen = [NSMutableArray array];
    for (AVCaptureDeviceFormat * f in dev->device.formats) {
      const CMVideoDimensions d = CMVideoFormatDescriptionGetDimensions(f.formatDescription);
      NSString * key = [NSString stringWithFormat:@"%dx%d", d.width, d.height];
      if ([seen containsObject:key]) continue;
      if (seen.count == index) {
        *width = (uint32_t)d.width;
        *height = (uint32_t)d.height;
        return V4L2C_BE_OK;
      }
      [seen addObject:key];
    }
    return V4L2C_BE_INVAL;
  }
}

int v4l2c_be_enum_frameinterval(v4l2c_backend_device * dev, uint32_t fourcc,
                                uint32_t width, uint32_t height, uint32_t index,
                                uint32_t * numerator, uint32_t * denominator)
{
  @autoreleasepool {
    if (cvFromV4l2(fourcc) == 0) return V4L2C_BE_INVAL;
    for (AVCaptureDeviceFormat * f in dev->device.formats) {
      const CMVideoDimensions d = CMVideoFormatDescriptionGetDimensions(f.formatDescription);
      if ((uint32_t)d.width != width || (uint32_t)d.height != height) continue;
      uint32_t seen = 0;
      for (AVFrameRateRange * r in f.videoSupportedFrameRateRanges) {
        if (seen == index) {
          // V4L2 asks for the interval, not the rate.
          *numerator = (uint32_t)(r.minFrameDuration.value);
          *denominator = (uint32_t)(r.minFrameDuration.timescale);
          return V4L2C_BE_OK;
        }
        ++seen;
      }
    }
    return V4L2C_BE_INVAL;
  }
}

int v4l2c_be_set_format(v4l2c_backend_device * dev, uint32_t fourcc,
                        uint32_t width, uint32_t height, uint32_t fps)
{
  @autoreleasepool {
    const OSType cv = cvFromV4l2(fourcc);
    if (cv == 0) return V4L2C_BE_INVAL;

    // The device format closest to the request, preferring an exact size. AVFoundation will not
    // scale for us, so the active format decides the dimensions that actually arrive.
    AVCaptureDeviceFormat * chosen = nil;
    for (AVCaptureDeviceFormat * f in dev->device.formats) {
      const CMVideoDimensions d = CMVideoFormatDescriptionGetDimensions(f.formatDescription);
      if ((uint32_t)d.width == width && (uint32_t)d.height == height) { chosen = f; break; }
    }
    if (chosen == nil) return V4L2C_BE_INVAL;

    NSError * err = nil;
    if ([dev->device lockForConfiguration:&err]) {
      dev->device.activeFormat = chosen;
      // Clamped to what the chosen format supports, so an out-of-range rate is corrected rather
      // than refused; VIDIOC_G_PARM then reports what was actually set.
      double want = fps > 0 ? (double)fps : 30.0;
      for (AVFrameRateRange * r in chosen.videoSupportedFrameRateRanges) {
        if (want < r.minFrameRate) want = r.minFrameRate;
        if (want > r.maxFrameRate) want = r.maxFrameRate;
      }
      const CMTime dur = CMTimeMake(1, (int32_t)(want + 0.5));
      dev->device.activeVideoMinFrameDuration = dur;
      dev->device.activeVideoMaxFrameDuration = dur;
      [dev->device unlockForConfiguration];
      dev->fps = (uint32_t)(want + 0.5);
    } else {
      return V4L2C_BE_BUSY;
    }

    dev->output.videoSettings = @{(id)kCVPixelBufferPixelFormatTypeKey : @(cv)};
    dev->fourcc = fourcc;
    const CMVideoDimensions d = CMVideoFormatDescriptionGetDimensions(chosen.formatDescription);
    dev->width = (uint32_t)d.width;
    dev->height = (uint32_t)d.height;
    return V4L2C_BE_OK;
  }
}

void v4l2c_be_get_format(v4l2c_backend_device * dev, uint32_t * fourcc,
                         uint32_t * width, uint32_t * height, uint32_t * fps)
{
  *fourcc = dev->fourcc;
  *width = dev->width;
  *height = dev->height;
  *fps = dev->fps;
}

int v4l2c_be_start(v4l2c_backend_device * dev, v4l2c_frame_fn cb, void * user)
{
  @autoreleasepool {
    if (dev->running) return V4L2C_BE_OK;
    dev->sink.cb = cb;
    dev->sink.user = user;
    [dev->output setSampleBufferDelegate:dev->sink queue:dev->queue];
    [dev->session startRunning];
    if (!dev->session.isRunning) return V4L2C_BE_IO;
    dev->running = true;
    return V4L2C_BE_OK;
  }
}

int v4l2c_be_stop(v4l2c_backend_device * dev)
{
  @autoreleasepool {
    if (!dev->running) return V4L2C_BE_OK;
    [dev->session stopRunning];
    [dev->output setSampleBufferDelegate:nil queue:nullptr];
    dev->sink.cb = nullptr;
    dev->running = false;
    return V4L2C_BE_OK;
  }
}

// Controls. AVFoundation on macOS exposes far fewer than UVC does, and only these have a faithful
// V4L2 counterpart. Anything else returns INVAL, so a caller sees it absent rather than being given
// a value that does not correspond to the control it asked for.
// Zoom is deliberately absent: AVCaptureDevice.videoZoomFactor is declared unavailable on macOS
// (it is an iOS API), and there is no macOS equivalent to map V4L2_CID_ZOOM_ABSOLUTE onto.
// Brightness, contrast and the rest are absent for the same reason -- AVFoundation offers exposure
// and focus MODE, not the per-unit UVC controls, so there is nothing honest to report for them.
int v4l2c_be_get_ctrl(v4l2c_backend_device * dev, uint32_t cid, int32_t * value)
{
  @autoreleasepool {
    switch (cid) {
      case V4L2_CID_FOCUS_AUTO:
        if (![dev->device isFocusModeSupported:AVCaptureFocusModeContinuousAutoFocus]) {
          return V4L2C_BE_INVAL;
        }
        *value = dev->device.focusMode == AVCaptureFocusModeContinuousAutoFocus ? 1 : 0;
        return V4L2C_BE_OK;
      case V4L2_CID_EXPOSURE_AUTO:
        if (![dev->device isExposureModeSupported:AVCaptureExposureModeContinuousAutoExposure]) {
          return V4L2C_BE_INVAL;
        }
        // V4L2 uses 3 for aperture-priority auto and 1 for manual.
        *value = dev->device.exposureMode == AVCaptureExposureModeContinuousAutoExposure ? 3 : 1;
        return V4L2C_BE_OK;
      default:
        return V4L2C_BE_INVAL;
    }
  }
}

int v4l2c_be_set_ctrl(v4l2c_backend_device * dev, uint32_t cid, int32_t value)
{
  @autoreleasepool {
    NSError * err = nil;
    if (![dev->device lockForConfiguration:&err]) return V4L2C_BE_BUSY;
    int rc = V4L2C_BE_INVAL;
    switch (cid) {
      case V4L2_CID_FOCUS_AUTO: {
        const AVCaptureFocusMode m = value ? AVCaptureFocusModeContinuousAutoFocus
                                           : AVCaptureFocusModeLocked;
        if ([dev->device isFocusModeSupported:m]) { dev->device.focusMode = m; rc = V4L2C_BE_OK; }
        break;
      }
      case V4L2_CID_EXPOSURE_AUTO: {
        const AVCaptureExposureMode m = (value == 1) ? AVCaptureExposureModeLocked
                                                     : AVCaptureExposureModeContinuousAutoExposure;
        if ([dev->device isExposureModeSupported:m]) { dev->device.exposureMode = m; rc = V4L2C_BE_OK; }
        break;
      }
      default: break;
    }
    [dev->device unlockForConfiguration];
    return rc;
  }
}

int v4l2c_be_ctrl_range(v4l2c_backend_device * dev, uint32_t cid,
                        int32_t * min, int32_t * max, int32_t * step, int32_t * def)
{
  @autoreleasepool {
    switch (cid) {
      case V4L2_CID_FOCUS_AUTO:
        *min = 0; *max = 1; *step = 1; *def = 1;
        return V4L2C_BE_OK;
      case V4L2_CID_EXPOSURE_AUTO:
        *min = 1; *max = 3; *step = 2; *def = 3;
        return V4L2C_BE_OK;
      default:
        return V4L2C_BE_INVAL;
    }
  }
}
