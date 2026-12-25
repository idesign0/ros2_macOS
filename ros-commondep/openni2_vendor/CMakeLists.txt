cmake_minimum_required(VERSION 3.16)
project(openni2_vendor NONE)

find_package(ament_cmake REQUIRED)

# OpenNI2 (Apache-2.0), built from idesign0/id_OpenNI2 so openni2_camera has something to find.
#
# The old skip note said OpenNI2 "was EOL'd by upstream (Apple acquired PrimeSense/discontinued the
# SDK) and was never packaged for macOS ARM; no Homebrew formula, no pkg-config file, no vendored
# source in this tree". The history is right and the conclusion was not: the source is Apache-2.0 and
# still builds, and it needs no source changes at all on macOS. Three build-system problems were in
# the way, all fixed in the fork:
#   - uname -m says arm64, and the host-platform test matched "arm" by substring, so it picked
#     Platform.Arm -- a 32-bit ARMv7 Linux config (-march=armv7-a -mfpu=neon -mfloat-abi=softfp)
#     whose flags Apple clang rejects outright.
#   - no Platform.Arm64 existed.
#   - libusb was assumed to be on an implicit include path, as it is on Debian.
#
# It is a GNU make build, not CMake, so this drives make directly and then lays the result out the
# way a Debian libopenni2-dev does, which is what openni2_camera expects: headers under
# include/openni2, libOpenNI2.dylib and its OpenNI2/Drivers/ directory in lib, and a libopenni2.pc.
# The drivers must sit next to the library, since OpenNI2 dlopen()s them from a path relative to
# itself at runtime -- that is how PS1080 (Kinect/Xtion) and PSLink (Structure) get loaded.
include(ExternalProject)

find_program(MAKE_EXE NAMES gmake make REQUIRED)

ExternalProject_Add(openni2
  GIT_REPOSITORY https://github.com/idesign0/id_OpenNI2.git
  GIT_TAG        master
  GIT_SHALLOW    TRUE
  PREFIX         ${CMAKE_CURRENT_BINARY_DIR}/openni2
  CONFIGURE_COMMAND ""
  # PKG_CONFIG_PATH is passed through so the Darwin libusb lookup in the fork resolves against the
  # same brew prefix the rest of this build uses.
  BUILD_COMMAND  ${CMAKE_COMMAND} -E env
                   "PKG_CONFIG_PATH=$ENV{PKG_CONFIG_PATH}"
                   ${MAKE_EXE} -C <SOURCE_DIR> -j4
  BUILD_IN_SOURCE FALSE
  # Upstream has no install target at all; it only drops its output in Bin/<Platform>-<Cfg>.
  INSTALL_COMMAND ${CMAKE_COMMAND}
                    -DSRC=<SOURCE_DIR>
                    -DDEST=${CMAKE_INSTALL_PREFIX}
                    -P ${CMAKE_CURRENT_LIST_DIR}/install_openni2.cmake
)

ament_package()
