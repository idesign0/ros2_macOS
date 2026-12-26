// A ROS 2 camera node for macOS, built on AVFoundation with no V4L2 anywhere in it.
//
// This is the counterpart to v4l2_compat, not a replacement. That package presents a V4L2 device to
// the camera nodes written against one -- usb_cam, v4l2_camera -- so their parameters and launch
// files keep working. This node skips the translation: no V4L2 structures, no ioctl dispatch, no
// buffer ring, no mmap indirection. For new work it is the simpler of the two paths.
//
// It shares v4l2_compat's capture backend rather than duplicating it, so there is one place where
// AVFoundation is spoken to and one set of format and control mappings to keep correct.
#ifndef AVF_CAMERA__AVF_CAMERA_NODE_HPP_
#define AVF_CAMERA__AVF_CAMERA_NODE_HPP_

#include <memory>
#include <string>

#include <rclcpp/rclcpp.hpp>
#include <sensor_msgs/msg/camera_info.hpp>
#include <sensor_msgs/msg/image.hpp>
#include <camera_info_manager/camera_info_manager.hpp>
#include <image_transport/image_transport.hpp>

#include <v4l2_compat/backend.h>

namespace avf_camera
{

class AvfCameraNode : public rclcpp::Node
{
public:
  explicit AvfCameraNode(const rclcpp::NodeOptions & options);
  ~AvfCameraNode() override;

private:
  bool openCamera();
  bool startStreaming();
  /// Called on the capture thread for every frame.
  static void frameArrived(const void * data, size_t bytes, void * self);
  void publishFrame(const void * data, size_t bytes);

  // Parameter names follow usb_cam and v4l2_camera, so a launch file written for either reads the
  // same way here.
  int device_index_{0};
  int width_{1280};
  int height_{720};
  int fps_{30};
  std::string pixel_format_{"yuyv"};
  std::string frame_id_{"camera"};
  std::string camera_name_{"default_cam"};
  std::string camera_info_url_;

  v4l2c_backend_device * dev_{nullptr};
  bool streaming_{false};
  uint32_t fourcc_{0};
  uint32_t actual_width_{0};
  uint32_t actual_height_{0};
  uint32_t actual_fps_{0};
  std::string encoding_;
  uint32_t step_{0};

  image_transport::CameraPublisher pub_;
  std::shared_ptr<camera_info_manager::CameraInfoManager> info_manager_;
};

}  // namespace avf_camera

#endif  // AVF_CAMERA__AVF_CAMERA_NODE_HPP_
