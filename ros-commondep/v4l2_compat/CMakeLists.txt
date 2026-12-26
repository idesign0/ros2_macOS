cmake_minimum_required(VERSION 3.16)
project(v4l2_compat C OBJCXX)

find_package(ament_cmake REQUIRED)

# A V4L2 capture device, as far as a ROS camera node can tell, backed by AVFoundation.
#
# AVFoundation and not libuvc, which this first used: libuvc enumerates a UVC camera on macOS and can
# never open one. The system's own UVC driver claims every video interface, libusb_claim_interface()
# returns LIBUSB_ERROR_ACCESS, and libusb_detach_kernel_driver() -- the call that makes this work on
# Linux against uvcvideo -- returns ACCESS as well. Measured against a Logitech C525: libusb opened
# the device, reported kernel_driver_active on interfaces 0-3 and refused every claim, while
# AVFoundation captured 64 frames in 3 s at 1920x1080 from the same camera. AVFoundation also reaches
# the built-in and Continuity cameras, which are not USB devices at all.
if(NOT APPLE)
  message(FATAL_ERROR
    "v4l2_compat is only for platforms without V4L2. On Linux the real uvcvideo driver and "
    "linux/videodev2.h are what the camera nodes should be using.")
endif()

add_library(v4l2_compat SHARED
  src/shim.c
  src/backend_avf.mm)
target_include_directories(v4l2_compat PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:include>)
# backend.h is public: it is the camera interface with no V4L2 in the way, which is what a node that
# does not want the translation layer should be built against. avf_camera is exactly that.
set_source_files_properties(src/backend_avf.mm PROPERTIES COMPILE_FLAGS "-fobjc-arc")
target_link_libraries(v4l2_compat
  "-framework AVFoundation"
  "-framework CoreMedia"
  "-framework CoreVideo"
  "-framework Foundation")
set_target_properties(v4l2_compat PROPERTIES C_VISIBILITY_PRESET default)

install(TARGETS v4l2_compat EXPORT v4l2_compat_targets
        ARCHIVE DESTINATION lib LIBRARY DESTINATION lib RUNTIME DESTINATION bin)
install(DIRECTORY include/ DESTINATION include)

ament_export_targets(v4l2_compat_targets HAS_LIBRARY_TARGET)
ament_export_include_directories(include)
ament_export_libraries(v4l2_compat)

if(BUILD_TESTING)
  # Runs with or without a camera. With one attached it goes all the way through STREAMON, DQBUF and
  # a frame; with none it covers enumeration, the device-absent path and descriptor ownership. The
  # earlier version of this test could only do the latter, and that is exactly how a backend that
  # could never open a camera passed it -- "no camera" and "camera present but unopenable" both look
  # like a failed open, so the test now says which case it is in and asserts accordingly.
  add_executable(test_v4l2_compat test/test_shim.c)
  target_link_libraries(test_v4l2_compat v4l2_compat)
  target_include_directories(test_v4l2_compat PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
  add_test(NAME v4l2_compat_shim COMMAND test_v4l2_compat)
endif()

ament_package()
