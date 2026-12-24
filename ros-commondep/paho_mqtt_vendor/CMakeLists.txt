cmake_minimum_required(VERSION 3.16)
project(paho_mqtt_vendor NONE)

# Eclipse Paho MQTT, built from source because Homebrew has neither half: paho-mqtt-c was deleted
# from homebrew-core and paho-mqtt-cpp was never there. mqtt_client calls find_library() on these
# directly, so on macOS there is otherwise nothing to find.
#
# Both tags below build on macOS 27.2 arm64 with Apple clang and no source patches; the C++ wrapper
# only needs CMAKE_PREFIX_PATH pointing at the C library installed a step earlier. OPENSSL_ROOT_DIR
# is passed explicitly because openssl@3 is keg-only.
include(ExternalProject)

set(_paho_prefix "${CMAKE_INSTALL_PREFIX}/opt/paho-mqtt")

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
