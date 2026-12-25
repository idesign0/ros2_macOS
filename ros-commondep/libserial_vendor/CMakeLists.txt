cmake_minimum_required(VERSION 3.16)
project(libserial_vendor NONE)

find_package(ament_cmake REQUIRED)

# crayzeewulf/libserial, built from source because homebrew-core deleted the formula and
# feetech_ros2_driver locates it with pkg_check_modules(libserial) -- so a pkg-config file has to
# exist somewhere on PKG_CONFIG_PATH.
#
# The library needs no patching on macOS: its only Linux-specific include, <linux/serial.h>, is
# already behind #ifdef __linux__ upstream, and the serial_struct/TIOCGSERIAL uses behind it go
# with it. Tests are off because they pull gtest, which this build has no reason to fetch.
include(ExternalProject)


# ament_cmake rather than a plain cmake project, and installed into this package's own prefix rather
# than into an opt/<name> subdir of it. Both are needed for consumers to find this at all. They
# locate it with find_library / find_path / pkg_check_modules, which search CMAKE_PREFIX_PATH and
# PKG_CONFIG_PATH -- and for a plain cmake package colcon never puts the prefix on CMAKE_PREFIX_PATH.
# colcon generates share/<pkg>/package.dsv itself, listing only the hooks it infers (dyld_library_path
# and pkg_config_path, from lib/ and lib/pkgconfig), and it infers a cmake_prefix_path hook only from
# an installed CMake config package. So a hand-written share/<pkg>/hook/<pkg>.dsv is installed and
# then never sourced, and the consumer fails exactly as if nothing had been built. That is what the
# earlier version of this file did, and mqtt_client and feetech_ros2_driver both failed on it.
# ament_package() installs a config package, which is what puts this prefix on CMAKE_PREFIX_PATH,
# and the plain lib/ + include/ layout is where the other two hooks already point.
set(_ls_prefix "${CMAKE_INSTALL_PREFIX}")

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

ament_package()
