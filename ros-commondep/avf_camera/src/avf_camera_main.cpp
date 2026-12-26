#include <memory>
#include <rclcpp/rclcpp.hpp>
#include "avf_camera/avf_camera_node.hpp"

int main(int argc, char ** argv)
{
  rclcpp::init(argc, argv);
  rclcpp::spin(std::make_shared<avf_camera::AvfCameraNode>(rclcpp::NodeOptions{}));
  rclcpp::shutdown();
  return 0;
}
