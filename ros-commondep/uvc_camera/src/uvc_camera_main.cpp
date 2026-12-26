#include <memory>
#include <rclcpp/rclcpp.hpp>
#include "uvc_camera/uvc_camera_node.hpp"

int main(int argc, char ** argv)
{
  rclcpp::init(argc, argv);
  rclcpp::spin(std::make_shared<uvc_camera::UvcCameraNode>(rclcpp::NodeOptions{}));
  rclcpp::shutdown();
  return 0;
}
