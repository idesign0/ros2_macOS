#include "uvc_camera/uvc_camera_node.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace uvc_camera
{

namespace
{

/// Maps the pixel_format parameter onto a libuvc frame format. The names match the ones usb_cam and
/// v4l2_camera accept, so an existing launch file does not have to be rewritten.
uvc_frame_format formatFromName(const std::string & name)
{
  std::string n;
  std::transform(name.begin(), name.end(), std::back_inserter(n), ::tolower);
  if (n == "yuyv" || n == "yuv422_yuy2" || n == "yuyv2rgb") return UVC_FRAME_FORMAT_YUYV;
  if (n == "uyvy" || n == "uyvy2rgb") return UVC_FRAME_FORMAT_UYVY;
  if (n == "mjpeg" || n == "mjpeg2rgb") return UVC_FRAME_FORMAT_MJPEG;
  if (n == "mono8" || n == "grey" || n == "gray8") return UVC_FRAME_FORMAT_GRAY8;
  if (n == "mono16" || n == "gray16") return UVC_FRAME_FORMAT_GRAY16;
  if (n == "nv12") return UVC_FRAME_FORMAT_NV12;
  if (n == "rgb8" || n == "rgb24") return UVC_FRAME_FORMAT_RGB;
  if (n == "bgr8" || n == "bgr24") return UVC_FRAME_FORMAT_BGR;
  return UVC_FRAME_FORMAT_UNKNOWN;
}

}  // namespace

UvcCameraNode::UvcCameraNode(const rclcpp::NodeOptions & options)
: rclcpp::Node("uvc_camera", options)
{
  // vendor_id/product_id/serial pick a specific camera; device_index picks the Nth enumerated one
  // and is only consulted when none of the three is set. Declared as strings for the ids so they can
  // be given in hex in a launch file, which is how they are usually written down.
  const auto vid = declare_parameter<std::string>("vendor_id", "0");
  const auto pid = declare_parameter<std::string>("product_id", "0");
  vendor_id_ = static_cast<int>(std::strtol(vid.c_str(), nullptr, 0));
  product_id_ = static_cast<int>(std::strtol(pid.c_str(), nullptr, 0));
  serial_ = declare_parameter<std::string>("serial", "");
  device_index_ = declare_parameter<int>("device_index", 0);
  width_ = declare_parameter<int>("image_width", 640);
  height_ = declare_parameter<int>("image_height", 480);
  fps_ = declare_parameter<int>("framerate", 30);
  pixel_format_ = declare_parameter<std::string>("pixel_format", "yuyv");
  frame_id_ = declare_parameter<std::string>("frame_id", "camera");
  camera_name_ = declare_parameter<std::string>("camera_name", "default_cam");
  camera_info_url_ = declare_parameter<std::string>("camera_info_url", "");

  info_manager_ = std::make_shared<camera_info_manager::CameraInfoManager>(
    this, camera_name_, camera_info_url_);
  pub_ = image_transport::create_camera_publisher(this, "image_raw");
  compressed_pub_ = create_publisher<sensor_msgs::msg::CompressedImage>(
    "image_raw/compressed", rclcpp::SensorDataQoS());
  compressed_info_pub_ = create_publisher<sensor_msgs::msg::CameraInfo>(
    "camera_info", rclcpp::SensorDataQoS());

  if (!openCamera()) {
    // Left to the caller to decide what to do about it. Throwing here would take the process down,
    // and a camera that is not plugged in yet is a normal thing for a robot to be started without.
    RCLCPP_ERROR(get_logger(), "no camera opened; the node is running but will not publish");
    return;
  }
  if (!startStreaming()) {
    RCLCPP_ERROR(get_logger(), "camera opened but streaming could not be started");
  }
}

UvcCameraNode::~UvcCameraNode()
{
  closeCamera();
}

bool UvcCameraNode::openCamera()
{
  uvc_error_t res = uvc_init(&ctx_, nullptr);
  if (res < 0) {
    RCLCPP_ERROR(get_logger(), "uvc_init failed: %s", uvc_strerror(res));
    ctx_ = nullptr;
    return false;
  }

  if (vendor_id_ || product_id_ || !serial_.empty()) {
    res = uvc_find_device(
      ctx_, &dev_, vendor_id_, product_id_, serial_.empty() ? nullptr : serial_.c_str());
    if (res < 0) {
      RCLCPP_ERROR(
        get_logger(), "no camera matching vid=0x%04x pid=0x%04x serial='%s': %s",
        vendor_id_, product_id_, serial_.c_str(), uvc_strerror(res));
      return false;
    }
  } else {
    uvc_device_t ** list = nullptr;
    res = uvc_get_device_list(ctx_, &list);
    if (res < 0 || list == nullptr) {
      RCLCPP_ERROR(get_logger(), "uvc_get_device_list failed: %s", uvc_strerror(res));
      return false;
    }
    int count = 0;
    while (list[count] != nullptr) {++count;}
    if (device_index_ >= count) {
      RCLCPP_ERROR(
        get_logger(), "device_index %d requested but libuvc enumerated %d camera%s",
        device_index_, count, count == 1 ? "" : "s");
      uvc_free_device_list(list, 1);
      return false;
    }
    dev_ = list[device_index_];
    uvc_ref_device(dev_);
    uvc_free_device_list(list, 1);
  }

  res = uvc_open(dev_, &handle_);
  if (res < 0) {
    // UVC_ERROR_ACCESS here is almost always the camera privacy permission rather than anything
    // about the device, and it is worth saying so: the fix is in System Settings, not in the launch.
    if (res == UVC_ERROR_ACCESS) {
      RCLCPP_ERROR(
        get_logger(),
        "uvc_open was refused access. On macOS this is usually the camera privacy permission: "
        "allow camera access for the process running this node in System Settings > Privacy & "
        "Security > Camera.");
    } else {
      RCLCPP_ERROR(get_logger(), "uvc_open failed: %s", uvc_strerror(res));
    }
    handle_ = nullptr;
    return false;
  }

  uvc_device_descriptor_t * desc = nullptr;
  if (uvc_get_device_descriptor(dev_, &desc) == UVC_SUCCESS && desc != nullptr) {
    RCLCPP_INFO(
      get_logger(), "opened %s %s (%04x:%04x)",
      desc->manufacturer ? desc->manufacturer : "?",
      desc->product ? desc->product : "?",
      desc->idVendor, desc->idProduct);
    uvc_free_device_descriptor(desc);
  }
  return true;
}

bool UvcCameraNode::startStreaming()
{
  const uvc_frame_format fmt = formatFromName(pixel_format_);
  if (fmt == UVC_FRAME_FORMAT_UNKNOWN) {
    RCLCPP_ERROR(get_logger(), "pixel_format '%s' is not one this node knows", pixel_format_.c_str());
    return false;
  }

  uvc_error_t res = uvc_get_stream_ctrl_format_size(handle_, &ctrl_, fmt, width_, height_, fps_);
  if (res < 0) {
    // Worth listing what the camera does offer, because the usual cause is a width/height/rate
    // combination the device cannot do, and the answer is in its own descriptors.
    RCLCPP_ERROR(
      get_logger(), "camera cannot do %s %dx%d @ %d fps: %s",
      pixel_format_.c_str(), width_, height_, fps_, uvc_strerror(res));
    const uvc_format_desc_t * f = uvc_get_format_descs(handle_);
    for (; f != nullptr; f = f->next) {
      for (const uvc_frame_desc_t * fr = f->frame_descs; fr != nullptr; fr = fr->next) {
        RCLCPP_ERROR(get_logger(), "  available: %ux%u", fr->wWidth, fr->wHeight);
      }
    }
    return false;
  }

  res = uvc_start_streaming(handle_, &ctrl_, &UvcCameraNode::frameCallback, this, 0);
  if (res < 0) {
    RCLCPP_ERROR(get_logger(), "uvc_start_streaming failed: %s", uvc_strerror(res));
    return false;
  }
  streaming_ = true;
  RCLCPP_INFO(
    get_logger(), "streaming %s %dx%d @ %d fps", pixel_format_.c_str(), width_, height_, fps_);
  return true;
}

void UvcCameraNode::frameCallback(uvc_frame_t * frame, void * self)
{
  static_cast<UvcCameraNode *>(self)->handleFrame(frame);
}

void UvcCameraNode::handleFrame(uvc_frame_t * frame)
{
  if (frame == nullptr || frame->data == nullptr || frame->data_bytes == 0) {
    return;
  }

  auto img = std::make_unique<sensor_msgs::msg::Image>();
  img->header.stamp = now();
  img->header.frame_id = frame_id_;
  img->width = frame->width;
  img->height = frame->height;
  img->is_bigendian = 0;

  // Published in the camera's own format wherever sensor_msgs has an encoding for it, so no frame is
  // converted on this thread unnecessarily. MJPEG has no raw encoding, so those frames are decoded to
  // RGB by libuvc first; that is the one case where a copy and a decode happen here.
  switch (frame->frame_format) {
    case UVC_FRAME_FORMAT_YUYV:
      img->encoding = "yuv422_yuy2";
      img->step = frame->width * 2;
      break;
    case UVC_FRAME_FORMAT_UYVY:
      img->encoding = "yuv422";
      img->step = frame->width * 2;
      break;
    case UVC_FRAME_FORMAT_GRAY8:
      img->encoding = "mono8";
      img->step = frame->width;
      break;
    case UVC_FRAME_FORMAT_GRAY16:
      img->encoding = "mono16";
      img->step = frame->width * 2;
      break;
    case UVC_FRAME_FORMAT_RGB:
      img->encoding = "rgb8";
      img->step = frame->width * 3;
      break;
    case UVC_FRAME_FORMAT_BGR:
      img->encoding = "bgr8";
      img->step = frame->width * 3;
      break;
    case UVC_FRAME_FORMAT_MJPEG: {
      // An MJPEG frame from a UVC camera is a complete JPEG image, so CompressedImage is what it
      // actually is -- not a fallback for being unable to decode it. Publishing it as-is keeps the
      // capture thread free of a decode per frame, and anything that wants raw pixels gets them from
      // image_transport's republisher, which is the usual arrangement for a compressed camera topic.
      // (libuvc can decode MJPEG itself, but only when built with LIBUVC_HAS_JPEG, which the
      // Homebrew formula is not; relying on it would make the node's behaviour depend on how the
      // dependency happened to be compiled.)
      auto jpeg = std::make_unique<sensor_msgs::msg::CompressedImage>();
      jpeg->header = img->header;
      jpeg->format = "jpeg";
      jpeg->data.assign(
        static_cast<uint8_t *>(frame->data),
        static_cast<uint8_t *>(frame->data) + frame->data_bytes);
      auto jinfo = std::make_unique<sensor_msgs::msg::CameraInfo>(info_manager_->getCameraInfo());
      jinfo->header = img->header;
      compressed_pub_->publish(std::move(jpeg));
      compressed_info_pub_->publish(std::move(jinfo));
      return;
    }
    default:
      RCLCPP_WARN_THROTTLE(
        get_logger(), *get_clock(), 5000,
        "frame format %d has no sensor_msgs encoding here; dropping", frame->frame_format);
      return;
  }

  img->data.assign(
    static_cast<uint8_t *>(frame->data),
    static_cast<uint8_t *>(frame->data) + frame->data_bytes);

  auto info = std::make_unique<sensor_msgs::msg::CameraInfo>(info_manager_->getCameraInfo());
  info->header = img->header;
  pub_.publish(*img, *info);
}

void UvcCameraNode::closeCamera()
{
  if (streaming_ && handle_ != nullptr) {
    uvc_stop_streaming(handle_);
    streaming_ = false;
  }
  if (handle_ != nullptr) {uvc_close(handle_); handle_ = nullptr;}
  if (dev_ != nullptr) {uvc_unref_device(dev_); dev_ = nullptr;}
  if (ctx_ != nullptr) {uvc_exit(ctx_); ctx_ = nullptr;}
}

}  // namespace uvc_camera

#include <rclcpp_components/register_node_macro.hpp>
RCLCPP_COMPONENTS_REGISTER_NODE(uvc_camera::UvcCameraNode)
