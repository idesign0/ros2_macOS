cmake_minimum_required(VERSION 3.16)
project(paho_mqtt_vendor NONE)

find_package(ament_cmake REQUIRED)

# Eclipse Paho MQTT, built from source because Homebrew has neither half: paho-mqtt-c was deleted
# from homebrew-core and paho-mqtt-cpp was never there. mqtt_client calls find_library() on these
# directly, so on macOS there is otherwise nothing to find.
#
# Both tags below build on macOS 27.2 arm64 with Apple clang and no source patches; the C++ wrapper
# only needs CMAKE_PREFIX_PATH pointing at the C library installed a step earlier. OPENSSL_ROOT_DIR
# is passed explicitly because openssl@3 is keg-only.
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
set(_paho_prefix "${CMAKE_INSTALL_PREFIX}")

ExternalProject_Add(paho_mqtt_c
  GIT_REPOSITORY https://github.com/eclipse-paho/paho.mqtt.c.git
  GIT_TAG        v1.3.17
  GIT_SHALLOW    TRUE
  PREFIX         ${CMAKE_CURRENT_BINARY_DIR}/paho-c
  CMAKE_ARGS
    -DCMAKE_INSTALL_PREFIX=${_paho_prefix}
    -DCMAKE_BUILD_TYPE=Release
    -DCMAKE_OSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}
    -DOPENSSL_ROOT_DIR=/opt/homebrew/opt/openssl@3
    -DPAHO_WITH_SSL=ON
    -DPAHO_BUILD_SHARED=ON
    -DPAHO_BUILD_STATIC=OFF
    -DPAHO_BUILD_SAMPLES=OFF
    -DPAHO_BUILD_DOCUMENTATION=OFF
    -DPAHO_ENABLE_TESTING=OFF
)

ExternalProject_Add(paho_mqtt_cpp
  DEPENDS        paho_mqtt_c
  GIT_REPOSITORY https://github.com/eclipse-paho/paho.mqtt.cpp.git
  GIT_TAG        v1.7.0
  GIT_SHALLOW    TRUE
  PREFIX         ${CMAKE_CURRENT_BINARY_DIR}/paho-cpp
  CMAKE_ARGS
    -DCMAKE_INSTALL_PREFIX=${_paho_prefix}
    -DCMAKE_PREFIX_PATH=${_paho_prefix}
    -DCMAKE_BUILD_TYPE=Release
    -DCMAKE_OSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}
    -DOPENSSL_ROOT_DIR=/opt/homebrew/opt/openssl@3
    -DPAHO_WITH_SSL=ON
    -DPAHO_BUILD_SHARED=ON
    -DPAHO_BUILD_STATIC=OFF
    -DPAHO_BUILD_SAMPLES=OFF
    -DPAHO_BUILD_DOCUMENTATION=OFF
    -DPAHO_BUILD_TESTS=OFF
)

# An ament package that find_library()s Paho needs the libraries on its search path; the env hook
# puts the vendored prefix there the same way the other vendor packages do.
install(CODE "message(STATUS \"paho_mqtt_vendor installed under ${_paho_prefix}\")")
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/paho_mqtt_vendor.dsv
  "prepend-non-duplicate;CMAKE_PREFIX_PATH;opt/paho-mqtt\n")
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/paho_mqtt_vendor.dsv
        DESTINATION share/${PROJECT_NAME}/hook)
