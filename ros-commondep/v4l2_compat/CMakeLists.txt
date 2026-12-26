cmake_minimum_required(VERSION 3.16)
project(v4l2_compat C)

find_package(ament_cmake REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(LIBUVC REQUIRED libuvc)

# A V4L2 capture device, as far as a ROS camera node can tell, backed by libuvc. See src/shim.c for
# why libuvc rather than AVFoundation, and for the limits of what it provides.
if(NOT APPLE)
  message(FATAL_ERROR
    "v4l2_compat is only for platforms without V4L2. On Linux the real uvcvideo driver and "
    "linux/videodev2.h are what the camera nodes should be using.")
endif()

add_library(v4l2_compat SHARED src/shim.c)
target_include_directories(v4l2_compat PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:include>)
target_include_directories(v4l2_compat PRIVATE ${LIBUVC_INCLUDE_DIRS})
target_link_directories(v4l2_compat PRIVATE ${LIBUVC_LIBRARY_DIRS})
target_link_libraries(v4l2_compat PRIVATE ${LIBUVC_LIBRARIES})
target_compile_features(v4l2_compat PRIVATE c_std_11)
set_target_properties(v4l2_compat PROPERTIES C_VISIBILITY_PRESET default)

install(TARGETS v4l2_compat EXPORT v4l2_compat_targets
        ARCHIVE DESTINATION lib LIBRARY DESTINATION lib RUNTIME DESTINATION bin)
install(DIRECTORY include/ DESTINATION include)

# A consumer gets the headers AND the library from one find_package.
ament_export_targets(v4l2_compat_targets HAS_LIBRARY_TARGET)
ament_export_include_directories(include)
ament_export_libraries(v4l2_compat)

if(BUILD_TESTING)
  # Runs on a machine with no camera, which is the point: it covers enumeration, the device-absent
  # path, descriptor ownership, and that a non-camera path still reaches the real open().
  add_executable(test_v4l2_compat test/test_shim.c)
  target_link_libraries(test_v4l2_compat PRIVATE v4l2_compat)
  target_include_directories(test_v4l2_compat PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
  add_test(NAME v4l2_compat_headless COMMAND test_v4l2_compat)
endif()

ament_package()
