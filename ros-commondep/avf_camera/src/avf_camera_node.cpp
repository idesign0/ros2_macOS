#include "avf_camera/avf_camera_node.hpp"

#include <algorithm>
#include <string>

#include <linux/videodev2.h>   // for the fourcc constants, which v4l2_compat also defines

namespace avf_camera
{

namespace
{

/// Parameter name to fourcc. The spellings match usb_cam and v4l2_camera.
uint32_t fourccFromName(const std::string & name)
{
  std::string n;
  std::transform(name.begin(), name.end(), std::back_inserter(n), ::tolower);
  if (n == "yuyv" || n == "yuv422_yuy2" || n == "yuyv2rgb") return V4L2_PIX_FMT_YUYV;
  if (n == "uyvy" || n == "uyvy2rgb") return V4L2_PIX_FMT_UYVY;
  if (n == "nv12") return V4L2_PIX_FMT_NV12;
  if (n == "rgb8" || n == "rgb24") return V4L2_PIX_FMT_RGB24;
  if (n == "bgr8" || n == "bgr24") return V4L2_PIX_FMT_BGR24;
  return 0;
}

/// The sensor_msgs encoding for a fourcc, and the bytes per row. A format with no encoding is not
/// published at all rather than being labelled as something it is not.
bool encodingFor(uint32_t fourcc, uint32_t width, std::string & encoding, uint32_t & step)
{
  switch (fourcc) {
    case V4L2_PIX_FMT_YUYV: encoding = "yuv422_yuy2"; step = width * 2; return true;
    case V4L2_PIX_FMT_UYVY: encoding = "yuv422";      step = width * 2; return true;
    case V4L2_PIX_FMT_RGB24: encoding = "rgb8";       step = width * 3; return true;
    case V4L2_PIX_FMT_BGR24: encoding = "bgr8";       step = width * 3; return true;
    // NV12 is biplanar and sensor_msgs has no encoding for it. Rather than mislabel it, it is
    // refused at configuration time with a message naming the formats that do work.
    default: return false;
  }
}

}  // namespace

AvfCameraNode::AvfCameraNode(const rclcpp::NodeOptions & options)
: rclcpp::Node("avf_camera", options)
{
  device_index_ = declare_parameter<int>("device_index", 0);
  width_ = declare_parameter<int>("image_width", 1280);
  height_ = declare_parameter<int>("image_height", 720);
  fps_ = declare_parameter<int>("framerate", 30);
  pixel_format_ = declare_parameter<std::string>("pixel_format", "yuyv");
  frame_id_ = declare_parameter<std::string>("frame_id", "camera");
  camera_name_ = declare_parameter<std::string>("camera_name", "default_cam");
  camera_info_url_ = declare_parameter<std::string>("camera_info_url", "");

  info_manager_ = std::make_shared<camera_info_manager::CameraInfoManager>(
    this, camera_name_, camera_info_url_);
  pub_ = image_transport::create_camera_publisher(this, "image_raw");

  if (!openCamera()) {
    // Not fatal on purpose: a robot is often started before its camera is plugged in, and taking the
    // process down would be a worse answer than running and saying why nothing is published.
    RCLCPP_ERROR(get_logger(), "no camera opened; the node is running but will not publish");
    return;
  }
  if (!startStreaming()) {
    RCLCPP_ERROR(get_logger(), "camera opened but streaming could not be started");
  }
}

AvfCameraNode::~AvfCameraNode()
{
  if (dev_ != nullptr) {
    if (streaming_) v4l2c_be_stop(dev_);
    v4l2c_be_close(dev_);
    dev_ = nullptr;
  }
}

bool AvfCameraNode::openCamera()
{
  char err[200];
  const int rc = v4l2c_be_open(device_index_, &dev_, err, sizeof(err));
  if (rc != V4L2C_BE_OK) {
    RCLCPP_ERROR(get_logger(), "%s", err);
    if (rc == V4L2C_BE_ACCESS) {
      RCLCPP_ERROR(
        get_logger(),
        "camera access is refused for this process. Grant it in System Settings > Privacy & "
        "Security > Camera; a process launched from a terminal inherits that terminal's permission.");
    }
    dev_ = nullptr;
    return false;
  }

  char card[64] = {0};
  char bus[64] = {0};
  v4l2c_be_describe(dev_, card, sizeof(card), bus, sizeof(bus));
  RCLCPP_INFO(get_logger(), "opened '%s' (%s)", card, bus);
  return true;
}

bool AvfCameraNode::startStreaming()
{
  fourcc_ = fourccFromName(pixel_format_);
  if (fourcc_ == 0) {
    RCLCPP_ERROR(get_logger(), "pixel_format '%s' is not one this node knows", pixel_format_.c_str());
    return false;
  }

  if (v4l2c_be_set_format(dev_, fourcc_, static_cast<uint32_t>(width_),
                          static_cast<uint32_t>(height_), static_cast<uint32_t>(fps_))
      != V4L2C_BE_OK)
  {
    RCLCPP_ERROR(
      get_logger(), "the camera cannot do %s %dx%d; the sizes it does offer are:",
      pixel_format_.c_str(), width_, height_);
    for (uint32_t i = 0; i < 32; ++i) {
      uint32_t w = 0, h = 0;
      if (v4l2c_be_enum_framesize(dev_, fourcc_, i, &w, &h) != V4L2C_BE_OK) break;
      RCLCPP_ERROR(get_logger(), "  %ux%u", w, h);
    }
    return false;
  }

  v4l2c_be_get_format(dev_, &fourcc_, &actual_width_, &actual_height_, &actual_fps_);
  if (!encodingFor(fourcc_, actual_width_, encoding_, step_)) {
    RCLCPP_ERROR(
      get_logger(),
      "pixel_format '%s' has no sensor_msgs encoding, so it would have to be published mislabelled. "
      "Use yuyv, uyvy, rgb8 or bgr8.", pixel_format_.c_str());
    return false;
  }

  if (v4l2c_be_start(dev_, &AvfCameraNode::frameArrived, this) != V4L2C_BE_OK) {
    RCLCPP_ERROR(get_logger(), "the capture session would not start");
    return false;
  }
  streaming_ = true;
  RCLCPP_INFO(
    get_logger(), "streaming %s %ux%u @ %u fps as %s",
    pixel_format_.c_str(), actual_width_, actual_height_, actual_fps_, encoding_.c_str());
  return true;
}

void AvfCameraNode::frameArrived(const void * data, size_t bytes, void * self)
{
  static_cast<AvfCameraNode *>(self)->publishFrame(data, bytes);
}

void AvfCameraNode::publishFrame(const void * data, size_t bytes)
{
  if (data == nullptr || bytes == 0) return;

  sensor_msgs::msg::Image img;
  img.header.stamp = now();
  img.header.frame_id = frame_id_;
  img.width = actual_width_;
  img.height = actual_height_;
  img.encoding = encoding_;
  img.is_bigendian = 0;
  // The backend hands over rows as the capture buffer laid them out, and a row stride can exceed
  // width*bpp. step is taken from the actual byte count so a padded buffer is described correctly
  // rather than being read as if it were tightly packed.
  img.step = actual_height_ > 0 ? static_cast<uint32_t>(bytes / actual_height_) : step_;
  img.data.assign(
    static_cast<const uint8_t *>(data),
    static_cast<const uint8_t *>(data) + bytes);

  auto info = info_manager_->getCameraInfo();
  info.header = img.header;
  pub_.publish(img, info);
}

}  // namespace avf_camera

#include <rclcpp_components/register_node_macro.hpp>
RCLCPP_COMPONENTS_REGISTER_NODE(avf_camera::AvfCameraNode)
