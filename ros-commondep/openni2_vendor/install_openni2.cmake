# Installs the OpenNI2 make build, which has no install target of its own: it only leaves its output
# in Bin/<Platform>-<Cfg>/. The layout produced here is the one Debian's libopenni2-dev uses, because
# that is what openni2_camera's pkg_check_modules(libopenni2) expects to find.
#
# Invoked with -DSRC=<source dir> -DDEST=<install prefix>.

file(GLOB _bindirs "${SRC}/Bin/*-Release")
list(LENGTH _bindirs _n)
if(NOT _n EQUAL 1)
  message(FATAL_ERROR "openni2_vendor: expected exactly one Bin/*-Release directory, found ${_n}: ${_bindirs}")
endif()
list(GET _bindirs 0 _bin)

# The shared library itself.
file(GLOB _libs "${_bin}/libOpenNI2.dylib" "${_bin}/libOpenNI2.so*")
if(NOT _libs)
  message(FATAL_ERROR "openni2_vendor: no libOpenNI2 in ${_bin}")
endif()
file(INSTALL ${_libs} DESTINATION "${DEST}/lib")

# Upstream links it with a bare install name ("libOpenNI2.dylib"), so anything built against it would
# resolve the library only if its directory happened to be on DYLD_LIBRARY_PATH at runtime. Rewriting
# the id to @rpath lets the consumers' own rpath entries find it, which is how every other library in
# the prefix behaves. Guarded on APPLE so a Linux build of this package is unaffected.
if(APPLE)
  find_program(_install_name_tool install_name_tool)
  if(_install_name_tool)
    execute_process(COMMAND "${_install_name_tool}" -id "@rpath/libOpenNI2.dylib"
                            "${DEST}/lib/libOpenNI2.dylib"
                    RESULT_VARIABLE _rc)
    if(NOT _rc EQUAL 0)
      message(FATAL_ERROR "openni2_vendor: could not set the install name on libOpenNI2.dylib (${_rc})")
    endif()
  else()
    message(FATAL_ERROR "openni2_vendor: install_name_tool not found; libOpenNI2.dylib would keep a bare install name")
  endif()
endif()

# The device drivers, which must stay in a directory named OpenNI2/Drivers next to the library:
# OpenNI2 dlopen()s them at runtime from a path it builds relative to its own location, so a sensor
# is only usable if they are here. libPS1080 covers Kinect and Xtion, libPSLink the Structure Sensor.
file(GLOB _drivers "${_bin}/OpenNI2/Drivers/*")
if(NOT _drivers)
  message(FATAL_ERROR "openni2_vendor: no drivers in ${_bin}/OpenNI2/Drivers")
endif()
file(INSTALL ${_drivers} DESTINATION "${DEST}/lib/OpenNI2/Drivers")

# Public headers. openni2_camera does #include "OpenNI.h", so they go in their own include/openni2
# directory which the .pc below points at directly, exactly as libopenni2-dev does. Every
# subdirectory of Include/ comes along: OniPlatform.h selects a per-platform header by relative path
# -- MacOSX/OniPlatformMacOSX.h here -- so installing only the top-level .h files leaves OpenNI.h
# unable to include itself. Win32 and the Linux/Android trees are harmless and are kept so the same
# prefix stays usable if this is ever built elsewhere.
file(GLOB _hdrs "${SRC}/Include/*.h")
if(NOT _hdrs)
  message(FATAL_ERROR "openni2_vendor: no headers in ${SRC}/Include")
endif()
file(INSTALL ${_hdrs} DESTINATION "${DEST}/include/openni2")

file(GLOB _subdirs LIST_DIRECTORIES true "${SRC}/Include/*")
foreach(_d ${_subdirs})
  if(IS_DIRECTORY "${_d}")
    file(INSTALL "${_d}" DESTINATION "${DEST}/include/openni2")
  endif()
endforeach()

if(NOT EXISTS "${DEST}/include/openni2/MacOSX/OniPlatformMacOSX.h")
  message(FATAL_ERROR "openni2_vendor: MacOSX platform header missing after install; OpenNI.h cannot include itself")
endif()

# The pkg-config file upstream never ships. openni2_camera looks for the module "libopenni2" first
# and then "openni2", so both names are written; the second is a copy, not a symlink, to keep this
# working if the prefix is ever archived and unpacked somewhere that does not preserve links.
set(_pc "prefix=${DEST}
exec_prefix=\${prefix}
libdir=\${prefix}/lib
includedir=\${prefix}/include/openni2

Name: OpenNI2
Description: OpenNI2 natural interaction SDK (vendored for macOS by openni2_vendor)
Version: 2.2.0
Cflags: -I\${includedir}
Libs: -L\${libdir} -lOpenNI2
")
file(WRITE "${DEST}/lib/pkgconfig/libopenni2.pc" "${_pc}")
file(WRITE "${DEST}/lib/pkgconfig/openni2.pc" "${_pc}")

message(STATUS "openni2_vendor: installed libOpenNI2, ${_n} driver set and libopenni2.pc into ${DEST}")
