cmake_minimum_required(VERSION 3.16)
project(libserial_vendor NONE)

# crayzeewulf/libserial, built from source because homebrew-core deleted the formula and
# feetech_ros2_driver locates it with pkg_check_modules(libserial) -- so a pkg-config file has to
# exist somewhere on PKG_CONFIG_PATH.
#
# The library needs no patching on macOS: its only Linux-specific include, <linux/serial.h>, is
# already behind #ifdef __linux__ upstream, and the serial_struct/TIOCGSERIAL uses behind it go
# with it. Tests are off because they pull gtest, which this build has no reason to fetch.
include(ExternalProject)

set(_ls_prefix "${CMAKE_INSTALL_PREFIX}/opt/libserial")

ExternalProject_Add(libserial
  GIT_REPOSITORY https://github.com/crayzeewulf/libserial.git
  GIT_TAG        v1.1.1
  GIT_SHALLOW    TRUE
  PREFIX         ${CMAKE_CURRENT_BINARY_DIR}/libserial
  # Everything above BAUD_230400 is #ifdef __linux__ upstream; consumers that ask for one of those
  # rates will not compile on macOS. See ci_patch_libserial.sh for why the literals are correct here.
  PATCH_COMMAND  bash ${CMAKE_CURRENT_LIST_DIR}/ci_patch_libserial.sh <SOURCE_DIR>
  CMAKE_ARGS
    -DCMAKE_INSTALL_PREFIX=${_ls_prefix}
    -DCMAKE_BUILD_TYPE=Release
    -DCMAKE_OSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}
    -DLIBSERIAL_ENABLE_TESTING=OFF
    -DLIBSERIAL_BUILD_EXAMPLES=OFF
    -DLIBSERIAL_PYTHON_ENABLE=OFF
    -DLIBSERIAL_BUILD_DOCS=OFF
)

# Consumers find it through pkg-config and CMake, so both paths are put on the environment the
# same way the other vendor packages here do.
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/libserial_vendor.dsv
  "prepend-non-duplicate;CMAKE_PREFIX_PATH;opt/libserial\n"
  "prepend-non-duplicate;PKG_CONFIG_PATH;opt/libserial/lib/pkgconfig\n")
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/libserial_vendor.dsv
        DESTINATION share/${PROJECT_NAME}/hook)
