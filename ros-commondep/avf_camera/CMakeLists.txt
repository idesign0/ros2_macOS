cmake_minimum_required(VERSION 3.16)
project(avf_camera)

find_package(ament_cmake REQUIRED)
find_package(rclcpp REQUIRED)
find_package(rclcpp_components REQUIRED)
find_package(sensor_msgs REQUIRED)
find_package(camera_info_manager REQUIRED)
find_package(image_transport REQUIRED)
# The capture backend and the fourcc constants both come from v4l2_compat, so AVFoundation is spoken
# to in exactly one place and there is one set of format mappings to keep correct.
find_package(v4l2_compat REQUIRED)

if(NOT APPLE)
  message(FATAL_ERROR "avf_camera is an AVFoundation node and only builds on macOS.")
endif()

add_library(avf_camera_component SHARED src/avf_camera_node.cpp)
target_include_directories(avf_camera_component PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:include>)
# ci-lyrical-ament-target-deps: `ament_target_dependencies` is GONE in Lyrical. The
# ament_cmake_target_dependencies package still exists and is still exported by ament_cmake, but
# its -extras.cmake now includes only ament_get_recursive_properties.cmake -- the macro itself was
# dropped, so the call fails with `Unknown CMake command "ament_target_dependencies"` (base-2a of
# run 52956694502). Link the modern namespaced targets instead, which is the documented
# replacement. PUBLIC: every one of these appears in avf_camera_node.hpp, so consumers need them.
# ${sensor_msgs_TARGETS} rather than sensor_msgs::sensor_msgs -- the macOS linker does not chain
# DT_NEEDED, so each generated typesupport library has to be named explicitly.
target_link_libraries(avf_camera_component PUBLIC
  v4l2_compat::v4l2_compat
  rclcpp::rclcpp
  rclcpp_components::component
  camera_info_manager::camera_info_manager
  image_transport::image_transport
  ${sensor_msgs_TARGETS})
target_compile_features(avf_camera_component PRIVATE cxx_std_17)

rclcpp_components_register_node(avf_camera_component
  PLUGIN "avf_camera::AvfCameraNode"
  EXECUTABLE avf_camera_node)

add_executable(avf_camera_node_exe src/avf_camera_main.cpp)
target_link_libraries(avf_camera_node_exe PRIVATE avf_camera_component rclcpp::rclcpp)

install(TARGETS avf_camera_component
        EXPORT avf_camera_targets
        ARCHIVE DESTINATION lib LIBRARY DESTINATION lib RUNTIME DESTINATION bin)
install(TARGETS avf_camera_node_exe DESTINATION lib/${PROJECT_NAME})
install(DIRECTORY include/ DESTINATION include)
install(DIRECTORY launch DESTINATION share/${PROJECT_NAME})

ament_export_targets(avf_camera_targets HAS_LIBRARY_TARGET)
ament_export_include_directories(include)
ament_export_dependencies(rclcpp sensor_msgs camera_info_manager image_transport v4l2_compat)

ament_package()
