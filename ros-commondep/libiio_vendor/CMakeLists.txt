cmake_minimum_required(VERSION 3.16)
project(libiio_vendor NONE)

find_package(ament_cmake REQUIRED)

# analogdevicesinc/libiio, built from source so adi_iio (analogdevicesinc/iio_ros2) has an iio.h
# and a libiio to link. There is no homebrew-core formula, which is what the old skip note said --
# but "not in brew" was being read as "not portable", and that part was wrong. libiio needs no
# source patching at all on macOS. Two CMake options were doing the blocking:
#
#   OSX_FRAMEWORK (CMakeLists.txt) and OSX_PACKAGE (cmake/Install.cmake) both default to ON under
#   APPLE. OSX_PACKAGE also sets SKIP_INSTALL_ALL, so the ordinary install rules are skipped
#   entirely and the build ends in `pkgbuild`, which wants to write a system .pkg and needs root.
#   That is what "installs via a root-requiring pkgbuild" in the old note described: the default
#   packaging mode, not a limit of the library. With both OFF, upstream's normal install runs and
#   lays down lib/libiio.dylib + include/iio.h like any other prefix.
#
# v0.25 and not 1.x on purpose: 1.x moved the header to include/iio/iio.h and changed the API,
# while iio_ros2 does `#include <iio.h>` and calls the 0.x functions (iio_buffer_refill,
# iio_channel_convert, ...). It also locates them with a plain find_path/find_library rather than
# a config package, so putting this prefix on CMAKE_PREFIX_PATH is all the wiring it needs.
#
# Backends that come out enabled here: xml, network, ipv6 and usb (via brew libusb-1.0). The
# `local` backend is Linux sysfs and is correctly absent -- on macOS the useful paths are a network
# iiod or a USB device. dns-sd is left off; libiio does have a bonjour backend if iiod
# auto-discovery is ever wanted, but an explicit ip:/usb: URI does not need it.
#
# LGPL-2.1, so this builds and ships a SHARED library and consumers link it dynamically.
include(ExternalProject)

# Installed straight into this package's own prefix, NOT into an opt/<name> subdir. colcon puts the
# package prefix on CMAKE_PREFIX_PATH itself, so include/iio.h and lib/libiio.dylib are then found by
# adi_iio's plain find_path/find_library with no environment hook at all. A hook was tried first and
# does not work here: colcon generates share/<pkg>/package.dsv listing only the hooks it knows about
# (pkg_config_path), so a hand-written share/<pkg>/hook/<pkg>.dsv is installed but never sourced, and
# the find_path fails exactly as if the library were missing.
set(_iio_prefix "${CMAKE_INSTALL_PREFIX}")

ExternalProject_Add(libiio
  GIT_REPOSITORY https://github.com/analogdevicesinc/libiio.git
  GIT_TAG        v0.25
  GIT_SHALLOW    TRUE
  PREFIX         ${CMAKE_CURRENT_BINARY_DIR}/libiio
  CMAKE_ARGS
    -DCMAKE_INSTALL_PREFIX=${_iio_prefix}
    -DCMAKE_BUILD_TYPE=Release
    -DCMAKE_OSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}
    # v0.25 still asks for cmake_minimum_required below 3.5.
    -DCMAKE_POLICY_VERSION_MINIMUM=3.5
    -DBUILD_SHARED_LIBS=ON
    # The two that matter; see above.
    -DOSX_FRAMEWORK=OFF
    -DOSX_PACKAGE=OFF
    -DWITH_TESTS=OFF
    -DWITH_EXAMPLES=OFF
    -DWITH_DOC=OFF
    -DWITH_IIOD=OFF
    -DWITH_UTILS=OFF
    -DHAVE_DNS_SD=OFF
    -DENABLE_IPV6=ON
)

# ament_cmake, and not a plain cmake project, for one specific reason. adi_iio locates the library
# with a bare find_path/find_library, which search CMAKE_PREFIX_PATH -- and for a plain cmake package
# colcon never puts the prefix there. It generates share/<pkg>/package.dsv itself, listing only the
# hooks it infers (dyld_library_path and pkg_config_path here, because of lib/ and lib/pkgconfig),
# and it infers a cmake_prefix_path hook only from an installed CMake config package, which libiio
# has none of. A hand-written share/<pkg>/hook/<pkg>.dsv is installed and then never sourced, so the
# find_path fails exactly as if nothing had been built. ament_package() installs a config package of
# its own, which is what gets this prefix onto CMAKE_PREFIX_PATH.
ament_package()
