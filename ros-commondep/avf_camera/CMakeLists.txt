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
# Plain signature, matching ament_target_dependencies below: CMake refuses to mix plain and keyword
# forms of target_link_libraries on one target.
target_link_libraries(avf_camera_component v4l2_compat::v4l2_compat)
ament_target_dependencies(avf_camera_component
  rclcpp rclcpp_components sensor_msgs camera_info_manager image_transport)
target_compile_features(avf_camera_component PRIVATE cxx_std_17)

rclcpp_components_register_node(avf_camera_component
  PLUGIN "avf_camera::AvfCameraNode"
  EXECUTABLE avf_camera_node)

add_executable(avf_camera_node_exe src/avf_camera_main.cpp)
target_link_libraries(avf_camera_node_exe avf_camera_component)
ament_target_dependencies(avf_camera_node_exe rclcpp)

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
