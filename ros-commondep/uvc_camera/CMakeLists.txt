cmake_minimum_required(VERSION 3.16)
project(uvc_camera)

find_package(ament_cmake REQUIRED)
find_package(rclcpp REQUIRED)
find_package(rclcpp_components REQUIRED)
find_package(sensor_msgs REQUIRED)
find_package(camera_info_manager REQUIRED)
find_package(image_transport REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(LIBUVC REQUIRED libuvc)

add_library(uvc_camera_component SHARED src/uvc_camera_node.cpp)
target_include_directories(uvc_camera_component PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:include>)
# Both the module cflags and its library dirs: <PREFIX>_LIBRARIES from pkg_check_modules is a list of
# bare names, and on macOS libuvc is in a package-manager prefix the linker does not search.
# PUBLIC, not PRIVATE: uvc_camera_node.hpp includes <libuvc/libuvc.h> and holds libuvc types as
# members, so anything compiling against this component needs the include path as well.
target_include_directories(uvc_camera_component PUBLIC ${LIBUVC_INCLUDE_DIRS})
# PUBLIC as well. LIBUVC_LIBRARIES is the bare name "uvc", and the plain target_link_libraries below
# propagates that to anything linking this component -- including uvc_camera_node_exe -- so the
# directory has to propagate with it or the executable's link fails with "ld: library 'uvc' not found"
# even though the component itself linked.
target_link_directories(uvc_camera_component PUBLIC ${LIBUVC_LIBRARY_DIRS})
# Plain signature, with no PRIVATE/PUBLIC keyword. ament_target_dependencies() below uses the plain
# form of target_link_libraries internally, and CMake refuses to mix the two on one target:
# "All uses of target_link_libraries with a target must be either all-keyword or all-plain."
target_link_libraries(uvc_camera_component ${LIBUVC_LIBRARIES})
ament_target_dependencies(uvc_camera_component
  rclcpp rclcpp_components sensor_msgs camera_info_manager image_transport)
target_compile_features(uvc_camera_component PRIVATE cxx_std_17)

rclcpp_components_register_node(uvc_camera_component
  PLUGIN "uvc_camera::UvcCameraNode"
  EXECUTABLE uvc_camera_node)

add_executable(uvc_camera_node_exe src/uvc_camera_main.cpp)
target_link_libraries(uvc_camera_node_exe uvc_camera_component)
ament_target_dependencies(uvc_camera_node_exe rclcpp)

install(TARGETS uvc_camera_component
        EXPORT uvc_camera_targets
        ARCHIVE DESTINATION lib LIBRARY DESTINATION lib RUNTIME DESTINATION bin)
install(TARGETS uvc_camera_node_exe DESTINATION lib/${PROJECT_NAME})
install(DIRECTORY include/ DESTINATION include)
install(DIRECTORY launch DESTINATION share/${PROJECT_NAME})

ament_export_targets(uvc_camera_targets HAS_LIBRARY_TARGET)
ament_export_include_directories(include)
ament_export_dependencies(rclcpp sensor_msgs camera_info_manager image_transport)

ament_package()
