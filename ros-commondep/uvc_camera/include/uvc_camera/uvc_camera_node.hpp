// A ROS 2 camera node for USB Video Class devices, written against libuvc directly.
//
// This exists alongside v4l2_compat rather than instead of it. v4l2_compat lets the existing V4L2
// nodes (usb_cam, v4l2_camera) run here by presenting the interface they were written against; this
// node skips that translation and talks to libuvc itself, which means no V4L2 structures, no ioctl
// emulation and no mmap indirection. On a platform that never had V4L2 it is the more honest of the
// two paths, and it is the one to prefer for new work. The shim remains worthwhile because it keeps
// the established nodes, their parameters and their launch files usable unchanged.
#ifndef UVC_CAMERA__UVC_CAMERA_NODE_HPP_
#define UVC_CAMERA__UVC_CAMERA_NODE_HPP_

#include <memory>
#include <string>

#include <libuvc/libuvc.h>

#include <rclcpp/rclcpp.hpp>
#include <sensor_msgs/msg/camera_info.hpp>
#include <sensor_msgs/msg/compressed_image.hpp>
#include <sensor_msgs/msg/image.hpp>
#include <camera_info_manager/camera_info_manager.hpp>
#include <image_transport/image_transport.hpp>

namespace uvc_camera
{

class UvcCameraNode : public rclcpp::Node
{
public:
  explicit UvcCameraNode(const rclcpp::NodeOptions & options);
  ~UvcCameraNode() override;

private:
  bool openCamera();
  void closeCamera();
  bool startStreaming();
  /// Called on libuvc's own thread for every frame; converts and publishes.
  static void frameCallback(uvc_frame_t * frame, void * self);
  void handleFrame(uvc_frame_t * frame);

  // Parameters, named to match the equivalents in usb_cam and v4l2_camera so a launch file written
  // for either reads the same way here.
  int vendor_id_{0};
  int product_id_{0};
  std::string serial_;
  int device_index_{0};
  int width_{640};
  int height_{480};
  int fps_{30};
  std::string pixel_format_{"yuyv"};
  std::string frame_id_{"camera"};
  std::string camera_name_{"default_cam"};
  std::string camera_info_url_;

  uvc_context_t * ctx_{nullptr};
  uvc_device_t * dev_{nullptr};
  uvc_device_handle_t * handle_{nullptr};
  uvc_stream_ctrl_t ctrl_{};
  bool streaming_{false};

  image_transport::CameraPublisher pub_;
  // MJPEG frames are already JPEG, so they go out as CompressedImage on image_raw/compressed rather
  // than being decoded here. See handleFrame() for why that is the right representation and not a
  // workaround.
  rclcpp::Publisher<sensor_msgs::msg::CompressedImage>::SharedPtr compressed_pub_;
  rclcpp::Publisher<sensor_msgs::msg::CameraInfo>::SharedPtr compressed_info_pub_;
  std::shared_ptr<camera_info_manager::CameraInfoManager> info_manager_;
};

}  // namespace uvc_camera

#endif  // UVC_CAMERA__UVC_CAMERA_NODE_HPP_
