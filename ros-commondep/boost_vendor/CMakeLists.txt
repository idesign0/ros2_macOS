cmake_minimum_required(VERSION 3.20)
project(boost_vendor NONE)

# Boost source: the boostorg/boost superproject submodule (bump its tag to update Boost).
set(BOOST_VENDOR_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/boost" CACHE PATH "boostorg/boost checkout (submodule inside this package, so colcon never sees Boost's own CMakeLists as a package)")
# Boost.Python is built once per version: the distro's PYTHON_VERSION plus any extras
# (ci/distro/<distro>.env BOOST_PYTHON_VERSIONS, e.g. "3.11 3.13" for libfranka's 313).
if(DEFINED ENV{BOOST_PYTHON_VERSIONS} AND NOT "$ENV{BOOST_PYTHON_VERSIONS}" STREQUAL "")
  set(_pythons "$ENV{BOOST_PYTHON_VERSIONS}")
elseif(DEFINED ENV{PYTHON_VERSION} AND NOT "$ENV{PYTHON_VERSION}" STREQUAL "")
  set(_pythons "$ENV{PYTHON_VERSION}")
else()
  set(_pythons "3.11")
endif()
set(BOOST_VENDOR_PYTHONS "${_pythons}" CACHE STRING "Python versions for Boost.Python (space separated)")
separate_arguments(_py_list UNIX_COMMAND "${BOOST_VENDOR_PYTHONS}")

# Installed where everything else is installed, so every exported path is final already.
set(BOOST_VENDOR_PREFIX "${CMAKE_INSTALL_PREFIX}/opt/boost-1.89")
set(_stamp "${CMAKE_CURRENT_BINARY_DIR}/boost.stamp")

add_custom_command(
  OUTPUT "${_stamp}"
  COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/build_boost.sh"
          "${BOOST_VENDOR_SOURCE_DIR}" "${BOOST_VENDOR_PREFIX}" "${CMAKE_CURRENT_BINARY_DIR}/work" ${_py_list}
  COMMAND "${CMAKE_COMMAND}" -E touch "${_stamp}"
  DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/build_boost.sh"
  COMMENT "Building Boost from ${BOOST_VENDOR_SOURCE_DIR} (Python: ${BOOST_VENDOR_PYTHONS})"
  USES_TERMINAL VERBATIM)
add_custom_target(boost ALL DEPENDS "${_stamp}")

# Marker so colcon/ament can see the package as installed.
install(FILES package.xml DESTINATION share/${PROJECT_NAME})
install(CODE "file(WRITE \"${CMAKE_INSTALL_PREFIX}/share/ament_index/resource_index/packages/${PROJECT_NAME}\" \"\")")
