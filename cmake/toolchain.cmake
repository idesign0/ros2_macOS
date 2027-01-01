message(WARN " Toolchain.cmake is being used.")

# --- Detect if we are running in CI or local ---
if(CI_BUILD OR "$ENV{CI_BUILD}" STREQUAL "TRUE")
    set(IS_CI TRUE)
    message(STATUS "CI environment detected")
else()
    set(IS_CI FALSE)
    message(STATUS "Local environment detected")
endif()

# --- ci-distro-settings: what differs between distros ---
# The layered workflow exports ci/distro/<distro>.env into every build step's environment
# (DISTRO, PYTHON_VERSION, QT_MAJOR, CXX_STANDARD). The defaults are the values this file
# hard-coded before (kilted, Homebrew python@3.11, Qt 5, C++17), so a build without the
# settings -- local, or a branch whose .env lacks a key -- configures exactly as before.
macro(_ci_setting var env default)
  if(DEFINED ENV{${env}} AND NOT "$ENV{${env}}" STREQUAL "")
    set(${var} "$ENV{${env}}")
  else()
    set(${var} "${default}")
  endif()
endmacro()
_ci_setting(CI_DISTRO       DISTRO         "kilted")
_ci_setting(CI_PY_VER       PYTHON_VERSION "3.11")
_ci_setting(CI_QT_MAJOR     QT_MAJOR       "5")
_ci_setting(CI_CXX_STANDARD CXX_STANDARD   "17")
string(REPLACE "." "" CI_PY_NODOT "${CI_PY_VER}")                   # 3.11 -> 311 (boost_python311)
set(CI_PY_ROOT "/opt/homebrew/opt/python@${CI_PY_VER}/Frameworks/Python.framework/Versions/${CI_PY_VER}")
set(CI_PY_EXE  "/opt/homebrew/opt/python@${CI_PY_VER}/bin/python${CI_PY_VER}")
if(NOT CI_QT_MAJOR MATCHES "^[56]$")
  message(FATAL_ERROR "ci-distro-settings: QT_MAJOR must be 5 or 6, got '${CI_QT_MAJOR}'")
endif()

# --- Set workspace root ---
if(IS_CI)
    set(WORKSPACE_ROOT "$ENV{GITHUB_WORKSPACE}")
else()
    set(WORKSPACE_ROOT "$ENV{HOME}/${CI_DISTRO}-ros2")
endif()

# --- Helper macro for src/ paths ---
macro(WORKSPACE_PATH result_path relative_path)
    if(IS_CI)
        # CI: skip src/
        set(${result_path} "${WORKSPACE_ROOT}/${relative_path}")
    else()
        # Local: include src/
        set(${result_path} "${WORKSPACE_ROOT}/src/${relative_path}")
    endif()
endmacro()

# Set C++ standard -- unless the project was configured with an explicit -DCMAKE_CXX_STANDARD.
# A plain set() shadows that cache entry, which silently overrode the C++17 every ament_vendor /
# ExternalProject inner build asks for (they inherit this file through the CMAKE_TOOLCHAIN_FILE
# environment variable). gz_dartsim_vendor passes -DCMAKE_CXX_STANDARD=17 for DART 6.16.6, got C++20,
# and brew fmt 12 then rejects DART's runtime format string at compile time (lyrical 47687823349):
#   Logging-impl.hpp:119: error: call to consteval function 'fmt::fstring<double &>::fstring<103UL>'
if(NOT DEFINED CACHE{CMAKE_CXX_STANDARD})
  set(CMAKE_CXX_STANDARD ${CI_CXX_STANDARD})
endif()
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_BUILD_TYPE "Release" CACHE STRING "Build type" FORCE)

# --- ci-boost-debug-runtime: Boost's runtime tag is MSVC-only; never "debug" on macOS ---
# CMake's FindBoost module (and eigenpy's copy of it) set Boost_USE_DEBUG_RUNTIME TRUE when it is
# undefined and leave it set for the caller. A later config-mode lookup in the same project then
# rejects every release build: pinocchioConfig runs module-mode FindBoost, eigenpy 4.0's
# dependencies.cmake then asks BoostConfig for python3NN -> "No suitable build variant ...
# libboost_python315.dylib (release runtime, Boost_USE_DEBUG_RUNTIME=TRUE)"
# (kinematics_interface_pinocchio, linear_feedback_controller in kilted-python 47522811335).
# Defining it OFF here keeps both lookups on the release libraries (FindBoost keeps a defined value).
set(Boost_USE_DEBUG_RUNTIME OFF)

# --- ci-meta-no-std-fwd: range-v3's meta.hpp forward-declares std::allocator/pair/hash/less inside
#     libc++'s inline namespace (its Apple-clang branch). The macOS 27 SDK's libc++ declares them
#     differently -> "redefinition of 'allocator' as different kind of symbol" (meta.hpp:3793) in
#     every range-v3 user (autoware_lanelet2_utils, autoware_trajectory, autoware_velocity_smoother).
#     Both libraries ship a switch to use the real <memory>/<utility>/... instead; harmless on any SDK. ---
add_compile_definitions(META_NO_STD_FORWARD_DECLARATIONS RANGES_NO_STD_FORWARD_DECLARATIONS)

# --- block /usr/local/ completely ---
set(CMAKE_IGNORE_PATH
  /usr/local
)

# --- ensure correct stdlib ---
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -stdlib=libc++")

# ci-file-prefix-map (CI only): __FILE__ / debug paths become the paths a user has --
# the workspace (sources, build dirs, install) maps to relative / the formula prefix, the
# runner's Xcode SDK and clang resource dir (libc++ asserts, static archives) to the CLT
# copies, Homebrew kegs whose configs resolve to Cellar/<f>/<version> (OpenCV's inline
# headers) to the keg's vendored copy. The workspace maps were the workflow's CFLAGS/
# CXXFLAGS until jazzy 44117826051 showed them lost: this file's set(CMAKE_CXX_FLAGS ...)
# and the FORCE cache write below shadow the env-seeded cache, so 1901 binaries still
# named /Users/runner/work/... Apple clang applies the most specific map, so order is free.
if(IS_CI AND DEFINED ENV{ROS2_PREFIX} AND NOT DEFINED _CI_FILE_PREFIX_MAP_DONE)
  set(_CI_FILE_PREFIX_MAP_DONE TRUE)
  set(_ci_maps "")
  if(DEFINED ENV{GITHUB_WORKSPACE})
    string(APPEND _ci_maps " -ffile-prefix-map=$ENV{GITHUB_WORKSPACE}/install=$ENV{ROS2_PREFIX}"
                           " -ffile-prefix-map=$ENV{GITHUB_WORKSPACE}/=")
  endif()
  execute_process(COMMAND xcrun clang -print-resource-dir OUTPUT_VARIABLE _ci_res
                  OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  if(_ci_res MATCHES "^/Applications/.*/usr/lib/clang/([^/]+)$")
    string(APPEND _ci_maps " -ffile-prefix-map=${_ci_res}=/Library/Developer/CommandLineTools/usr/lib/clang/${CMAKE_MATCH_1}")
  endif()
  execute_process(COMMAND xcrun --show-sdk-path OUTPUT_VARIABLE _ci_sdk
                  OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  if(_ci_sdk)
    file(REAL_PATH "${_ci_sdk}" _ci_sdk_real)
    get_filename_component(_ci_sdk_dir "${_ci_sdk}" DIRECTORY)
    foreach(_ci_p "${_ci_sdk_real}" "${_ci_sdk}" "${_ci_sdk_dir}/MacOSX.sdk")
      string(APPEND _ci_maps " -ffile-prefix-map=${_ci_p}=/Library/Developer/CommandLineTools/SDKs/MacOSX.sdk")
    endforeach()
  endif()
  foreach(_ci_f opencv@4)
    if(EXISTS "/opt/homebrew/opt/${_ci_f}")
      file(REAL_PATH "/opt/homebrew/opt/${_ci_f}" _ci_keg)
      string(APPEND _ci_maps " -ffile-prefix-map=${_ci_keg}=$ENV{ROS2_PREFIX}/vendor/opt/${_ci_f}")
    endif()
  endforeach()
  foreach(_ci_lang C CXX OBJC OBJCXX)
    string(APPEND CMAKE_${_ci_lang}_FLAGS "${_ci_maps}")
  endforeach()
  unset(_ci_maps)
endif()

# Setting all the Build Tests Off
set(BUILD_TESTING OFF CACHE BOOL "Disable building tests" FORCE)
set(BUILD_UNIT_TESTS OFF CACHE BOOL "Disable building tests" FORCE)
set(BUILD_TESTS OFF CACHE BOOL "Disable building tests" FORCE)
# octovis is octomap's standalone Qt viewer, and this branch is Qt6-only: its moc output loses the
# destructor thunks of the Qt5 classes and the library fails to link -- "Undefined symbols:
# non-virtual thunk to ViewerSettings::~ViewerSettings()" and five more -- which took
# octomap-distribution down with it in base-1 of run 50078404479. jazzy, kilted and humble have
# carried this exact line for a long time; this branch simply never got it. Nothing outside the
# octomap repository uses octovis; consumers link octomap and octomath.
set(BUILD_OCTOVIS_SUBPROJECT OFF CACHE BOOL "Disable building octovis" FORCE)

# Make sure all workspace-installed packages are visible.
# ci-install-prefix: CI builds INTO the formula's prefix, /opt/homebrew/opt/ros2-<distro>
# (ROS2_PREFIX, a symlink to the workspace's install/), so every path a package records at
# build time -- configs, env hooks, compiled-in data/plugin dirs -- is already the installed
# one. Pointing the prefix path at the workspace dir instead would leak /Users/runner/... into
# every exported config that records where a dependency was found.
if(DEFINED ENV{ROS2_PREFIX} AND IS_DIRECTORY "$ENV{ROS2_PREFIX}")
  set(ROS_WORKSPACE_INSTALL "$ENV{ROS2_PREFIX}")
else()
  set(ROS_WORKSPACE_INSTALL "${WORKSPACE_ROOT}/install")
endif()
list(APPEND CMAKE_PREFIX_PATH "${ROS_WORKSPACE_INSTALL}")

# Homebrew's tl-expected ships tl-expected-config.cmake (hyphen); several
# ros2_control-family packages (om_gravity_compensation_controller,
# om_spring_actuator_controller, ...) call find_package(tl_expected)
# (underscore, matching their package.xml <depend>) -> name mismatch, never
# found by CMake's default search. Bridge via cmake/Modules/Findtl_expected.cmake.
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/Modules")

# --- Force Homebrew python@${CI_PY_VER} (was the python.org framework) ---
# The interpreter is the VERSIONED name: brew's framework bin has python3.X only.
set(PYTHON_EXECUTABLE "${CI_PY_EXE}" CACHE FILEPATH "Python ${CI_PY_VER} interpreter" FORCE)
set(Python3_EXECUTABLE "${CI_PY_EXE}" CACHE FILEPATH "Python ${CI_PY_VER} executable" FORCE)
set(Python3_ROOT_DIR "${CI_PY_ROOT}" CACHE PATH "Python3 root directory" FORCE)
# Make find_package(Python3) honor the forced executable/root instead of
# picking the runner newest. mrt FindBoostPython uses find_package(Python3).
set(Python3_FIND_STRATEGY LOCATION CACHE STRING "" FORCE)
set(Python3_FIND_UNVERSIONED_NAMES FIRST CACHE STRING "" FORCE)
# --- versionless FindPython pin: find_package(Python)/mrt AutoDeps derive the Boost
#     python component from THIS; pin it so consumers request boost_python${CI_PY_NODOT}
#     (present in the vendored boost-1.89), not the runner default's. ---
set(Python_EXECUTABLE "${CI_PY_EXE}" CACHE FILEPATH "Python ${CI_PY_VER} (versionless)" FORCE)
set(Python_ROOT_DIR "${CI_PY_ROOT}" CACHE PATH "Python ${CI_PY_VER} root (versionless)" FORCE)
set(Python_FIND_STRATEGY "LOCATION" CACHE STRING "" FORCE)

# Optional: if you want CMake to locate headers & libs too
set(PYTHON_LIBRARY "${CI_PY_ROOT}/lib/libpython${CI_PY_VER}.dylib" CACHE FILEPATH "Python ${CI_PY_VER} library" FORCE)
set(PYTHON_INCLUDE_DIR "${CI_PY_ROOT}/include/python${CI_PY_VER}" CACHE PATH "Python ${CI_PY_VER} include dir" FORCE)
# FindPython's Development search does not follow Python3_ROOT_DIR / the pinned interpreter:
# it took the python.org 3.11.9 framework locally and, with none on the runner, brew's default
# /opt/homebrew/Frameworks/Python.framework (3.15) -- lanelet2 and autoware_lanelet2_extension
# linked libpython3.15 beside boost_python311 (kilted-python 46499867959). Pin the artifacts.
set(Python3_LIBRARY "${CI_PY_ROOT}/lib/libpython${CI_PY_VER}.dylib" CACHE FILEPATH "" FORCE)
set(Python3_INCLUDE_DIR "${CI_PY_ROOT}/include/python${CI_PY_VER}" CACHE PATH "" FORCE)
set(Python_LIBRARY "${Python3_LIBRARY}" CACHE FILEPATH "" FORCE)
set(Python_INCLUDE_DIR "${Python3_INCLUDE_DIR}" CACHE PATH "" FORCE)

# Check the package/project name
# example-robot-data (example_robot_descriptions' CMake project) and roboplan_*: brew eigenpy asks
# the vendored Boost for component "python3", which boost_vendor's CMake BoostConfig cannot map
# ("Could not find ... boost_python3", lyrical 47687823349). roboplan_* reach eigenpy through
# roboplan_core -> pinocchio.
# crocoddyl, tsid and ndcurves (run 49231294443, ros-planning) reach eigenpy the same way:
#   CMake Error at .../boost-1.89/lib/cmake/Boost-1.89.0/BoostConfig.cmake:67:
#     Could not find a package configuration file provided by "boost_python3"
if("${CMAKE_PROJECT_NAME}" MATCHES "^(kinematics_interface_pinocchio|linear_feedback_controller|libfranka|franka_example_controllers|example-robot-data|example_robot_descriptions|roboplan_[a-z_]+|crocoddyl|tsid|ndcurves)$")
    message(STATUS "Stitching Boost and Boost-Python for ${CMAKE_PROJECT_NAME}")
    set(Boost_INCLUDE_DIR "/opt/homebrew/opt/boost/include" CACHE PATH "" FORCE)
    # ci-boost-python-glob: brew bumps its python3 (3.11 -> 3.14 -> 3.15 -> ...) and rebuilds
    # boost-python3 against it, so a hardcoded libboost_python314 goes stale on the next
    # runner image. eigenpy's SEARCH_FOR_BOOST_PYTHON derives the component name from the
    # Python it found (boost.cmake:114 "python${PYTHON_VERSION_MAJOR}${PYTHON_VERSION_MINOR}")
    # and then reads Boost_PYTHON<NNN>_LIBRARY_RELEASE, so a stale pin surfaces as
    #   Could NOT find Boost (missing: python315) (found version "1.92.0")
    # from eigenpyConfig.cmake -> boost.cmake:146. Register every versioned boost_python and
    # boost_numpy brew actually ships, under the exact variable name FindBoost derives.
    file(GLOB _ci_bp_libs
      "/opt/homebrew/opt/boost-python3/lib/libboost_python3*.dylib"
      "/opt/homebrew/opt/boost-python3/lib/libboost_numpy3*.dylib")
    foreach(_ci_bp IN LISTS _ci_bp_libs)
      if(_ci_bp MATCHES "libboost_(python|numpy)([0-9]+)\\.dylib$")
        string(TOUPPER "${CMAKE_MATCH_1}" _ci_bp_comp)
        set(Boost_${_ci_bp_comp}${CMAKE_MATCH_2}_LIBRARY_RELEASE "${_ci_bp}" CACHE FILEPATH "" FORCE)
        set(Boost_${_ci_bp_comp}${CMAKE_MATCH_2}_LIBRARY_DEBUG   "${_ci_bp}" CACHE FILEPATH "" FORCE)
        message(STATUS "ci-boost-python-glob: Boost_${_ci_bp_comp}${CMAKE_MATCH_2} -> ${_ci_bp}")
      endif()
    endforeach()
    unset(_ci_bp_libs)
    set(Boost_NO_SYSTEM_PATHS OFF CACHE BOOL "" FORCE)
    # Point CONFIG-mode find_package(Boost) (realtime_tools/hardware_interface extras that
    # do find_package(Boost) with no components) at brew boost's BoostConfig.cmake, else those
    # transitive finds fail: "Could not find a package configuration file provided by Boost".
    file(GLOB _brew_boost_cmake_dirs "/opt/homebrew/opt/boost/lib/cmake/Boost-*")
    if(_brew_boost_cmake_dirs)
        list(GET _brew_boost_cmake_dirs 0 _brew_boost_cmake_dir)
        set(Boost_DIR "${_brew_boost_cmake_dir}" CACHE PATH "" FORCE)
    endif()
    set(CMAKE_PREFIX_PATH "/opt/homebrew/opt/boost;${CMAKE_PREFIX_PATH}")
    # ci-boost-python-keg: every build job runs `brew unlink boost-python3` on purpose (so it
    # cannot mix into the rest of the tree), which removes /opt/homebrew/lib/cmake/boost_python-*
    # and boost_numpy-*. eigenpy's config then asks brew Boost's BoostConfig for the python
    # component (find_dependency(Boost ... python3NN)), which looks only beside itself:
    #   Could not find a package configuration file provided by "boost_python" (1.92.0)
    # (kinematics_interface_pinocchio, linear_feedback_controller in kilted-python 47312477712).
    # The keg's own config cannot be used in place: it includes ../BoostDetectToolset-<v>.cmake,
    # which lives in the boost keg, and it locates its libraries at <config dir>/../.. /lib. So
    # rebuild the linked layout for this project only, inside its build dir, as symlinks:
    #   <mirror>/lib/cmake/boost_python-<v>, boost_numpy-<v>  -> boost-python3 keg
    #   <mirror>/lib/cmake/BoostDetectToolset-<v>.cmake       -> boost keg
    #   <mirror>/lib/libboost_python3NN.dylib, libboost_numpy3NN.dylib -> boost-python3 keg
    # Nothing in Homebrew is relinked; the dylibs keep their keg install names.
    set(_ci_bpk "${CMAKE_BINARY_DIR}/ci-boost-python")
    file(GLOB _ci_bpk_cfg "/opt/homebrew/opt/boost-python3/lib/cmake/boost_python-*"
                          "/opt/homebrew/opt/boost-python3/lib/cmake/boost_numpy-*"
                          "/opt/homebrew/opt/boost/lib/cmake/BoostDetectToolset-*.cmake")
    file(GLOB _ci_bpk_lib "/opt/homebrew/opt/boost-python3/lib/libboost_*")
    if(_ci_bpk_cfg AND _ci_bpk_lib)
      file(MAKE_DIRECTORY "${_ci_bpk}/lib/cmake")
      foreach(_ci_bpk_src IN LISTS _ci_bpk_cfg _ci_bpk_lib)
        get_filename_component(_ci_bpk_name "${_ci_bpk_src}" NAME)
        if(_ci_bpk_src MATCHES "/cmake/")
          set(_ci_bpk_dst "${_ci_bpk}/lib/cmake/${_ci_bpk_name}")
        else()
          set(_ci_bpk_dst "${_ci_bpk}/lib/${_ci_bpk_name}")
        endif()
        if(NOT EXISTS "${_ci_bpk_dst}")
          file(CREATE_LINK "${_ci_bpk_src}" "${_ci_bpk_dst}" SYMBOLIC)
        endif()
      endforeach()
      set(CMAKE_PREFIX_PATH "${_ci_bpk};${CMAKE_PREFIX_PATH}")
    endif()
    unset(_ci_bpk_cfg)
    unset(_ci_bpk_lib)
else()
    message(STATUS "Using custom CMake Boost for ${CMAKE_PROJECT_NAME}")

    # Path to your custom Boost installation
    # boost_vendor (ros-commondep/boost_vendor) builds Boost from the boostorg/boost
    # submodule straight into the install prefix: use it once it is installed. Without it
    # (branches that still carry the prebuilt tree), the committed ros-commondep/boost-1.89.
    if(EXISTS "${ROS_WORKSPACE_INSTALL}/opt/boost-1.89/lib/cmake/Boost-1.89.0/BoostConfig.cmake")
      set(BOOST_ROOT "${ROS_WORKSPACE_INSTALL}/opt/boost-1.89")
    else()
      WORKSPACE_PATH(BOOST_ROOT "ros-commondep/boost-1.89")
    endif()
    set(BOOST_INCLUDEDIR "${BOOST_ROOT}/include" CACHE PATH "Boost include")
    set(BOOST_LIBRARYDIR "${BOOST_ROOT}/lib" CACHE PATH "Boost lib")

    # Ensure Boost can be found without searching system paths first
    set(CMAKE_PREFIX_PATH "${BOOST_ROOT};${CMAKE_PREFIX_PATH}")

    # Force modern CMake Boost behavior
    set(Boost_NO_SYSTEM_PATHS ON CACHE BOOL "Don't search system paths for Boost")
    set(Boost_NO_BOOST_CMAKE OFF CACHE BOOL "Allow BoostConfig.cmake if present")

    # Make sure CMake uses your Boost include & lib paths
    set(Boost_INCLUDE_DIRS "${BOOST_INCLUDEDIR}" CACHE PATH "Boost include dirs" FORCE)
    set(Boost_LIBRARY_DIRS "${BOOST_LIBRARYDIR}" CACHE PATH "Boost library dir" FORCE)

    include_directories(SYSTEM ${BOOST_INCLUDEDIR})
    link_directories(${BOOST_LIBRARYDIR})

    # Python-specific paths
    set(Boost_PYTHON_LIBRARY "${BOOST_LIBRARYDIR}/libboost_python${CI_PY_NODOT}.dylib" CACHE FILEPATH "Boost Python library")
    set(Boost_PYTHON_INCLUDE_DIR "${BOOST_INCLUDEDIR}" CACHE PATH "Boost Python include dir")
endif()



# --- RPATH settings for macOS ---
# ci-pkgconfig-keg: keg-only formulae (libpqxx/libpq) do not put their .pc on the default pkg-config
# path, so pkg_check_modules(libpqxx) (cx_cdb_*_plugin) fails. Add the keg pkgconfig dirs.
# beluga_vdb finds OpenVDB via MODULE mode + a glob of /usr/lib//FindOpenVDB.cmake (Linux only);
# point it at brew openvdb's CMake module dir so find_package(OpenVDB) resolves on macOS.
if(EXISTS "/opt/homebrew/opt/openvdb/lib/cmake/OpenVDB")
  set(OPENVDB_CMAKE_MODULE_PATH "/opt/homebrew/opt/openvdb/lib/cmake/OpenVDB" CACHE PATH "brew OpenVDB module dir" FORCE)
endif()
set(ENV{PKG_CONFIG_PATH} "/opt/homebrew/lib/pkgconfig:/opt/homebrew/opt/libpqxx/lib/pkgconfig:/opt/homebrew/opt/libpq/lib/pkgconfig:")

set(CMAKE_SKIP_RPATH FALSE)
set(CMAKE_BUILD_WITH_INSTALL_RPATH FALSE)
if(IS_CI)
    # CI: don't add absolute runner paths to install rpath (packaging vendors what lives
    # outside the prefix, e.g. the prebuilt boost-1.89, and adds the rpaths it needs).
    set(CMAKE_INSTALL_RPATH_USE_LINK_PATH FALSE)
    set(CMAKE_BUILD_RPATH "@loader_path/../lib;${BOOST_LIBRARYDIR}")
    set(CMAKE_INSTALL_RPATH
        "@loader_path/../lib"       # lib/libfoo.dylib
        "@loader_path/.."           # lib/sub/libfoo.dylib
        "@loader_path/../.."        # lib/sub/plugins/libfoo.dylib
        "@loader_path/../../.."     # lib/python3.X/site-packages/pkg/libfoo.dylib
        "@loader_path/../../../.."  # lib/sub/plugins/gui/GzSim/libfoo.dylib
    )
    # boost_vendor installs Boost INSIDE the prefix (opt/boost-1.89/lib), which none of the
    # @loader_path entries reaches and packaging no longer vendors (it is not outside the tree).
    # Its lib dir is already the final, installed path (/opt/homebrew/opt/ros2-<distro>/...), so
    # it is not a runner path: add it. The prebuilt tree (outside the prefix) keeps the old rule.
    string(FIND "${BOOST_LIBRARYDIR}" "${ROS_WORKSPACE_INSTALL}/" _ci_boost_in_prefix)
    if(_ci_boost_in_prefix EQUAL 0)
      list(APPEND CMAKE_INSTALL_RPATH "${BOOST_LIBRARYDIR}")
    endif()
    unset(_ci_boost_in_prefix)
else()
    # Local: boost lives outside install/, so embed its path explicitly.
    set(CMAKE_INSTALL_RPATH_USE_LINK_PATH TRUE)
    set(CMAKE_BUILD_RPATH "@loader_path/../lib;${BOOST_LIBRARYDIR}")
    set(CMAKE_INSTALL_RPATH "@loader_path/../lib;${BOOST_LIBRARYDIR}")
endif()

# Ceres
set(BUILD_BENCHMARKS OFF CACHE BOOL "Disable building benchmarks" FORCE) 
set(BUILD_EXAMPLES OFF CACHE BOOL "Disable building examples" FORCE)
set(Ceres_DIR "${ROS_WORKSPACE_INSTALL}/lib/cmake/Ceres" CACHE PATH "Ceres Solver CMake path" FORCE)

# --- yaml-cpp ---
# Through Kilted, yaml_cpp_vendor builds yaml-cpp into opt/yaml_cpp_vendor. Lyrical's is only a find
# shim (find_package(yaml-cpp CONFIG), else pkg-config "yaml-cpp-0.8"), so yaml-cpp comes from Homebrew
# (ci/distro/lyrical.env BREW_BASE). Pinning everything below to the absent vendor prefix failed the
# shim and left CI_YAML_CPP_LIB / the include dir dangling:
#   Could NOT find yaml-cpp (missing: YAML_PKG_CONFIG_FOUND)   (email, lyrical 47687823349)
set(_ci_yaml_prefix "${ROS_WORKSPACE_INSTALL}/opt/yaml_cpp_vendor")
if(NOT EXISTS "${_ci_yaml_prefix}/lib/cmake/yaml-cpp" AND EXISTS "/opt/homebrew/opt/yaml-cpp/lib/cmake/yaml-cpp")
  set(_ci_yaml_prefix "/opt/homebrew/opt/yaml-cpp")
endif()
set(YAML_CPP_PREFIX "${_ci_yaml_prefix}" CACHE PATH "yaml-cpp prefix")
unset(_ci_yaml_prefix)

# Make CMake find the config
list(APPEND CMAKE_PREFIX_PATH "${YAML_CPP_PREFIX}")

# Config file directory
set(yaml-cpp_DIR "${YAML_CPP_PREFIX}/lib/cmake/yaml-cpp" CACHE PATH "yaml-cpp config directory")

# Explicit include dirs and library (optional)
set(YAML_CPP_INCLUDE_DIRS "${YAML_CPP_PREFIX}/include" CACHE PATH "yaml-cpp include directory")
set(YAML_CPP_LIBRARIES "${YAML_CPP_PREFIX}/lib/libyaml-cpp.dylib" CACHE FILEPATH "yaml-cpp library")
# A PRIVATE, unclobberable handle on the vendored yaml-cpp. YAML_CPP_LIBRARIES has TWO meanings
# here: the absolute path set just above (before anyone calls find_package), and the yaml-cpp::yaml-cpp
# TARGET NAME that the vendor config deliberately sets (see the yaml_cpp_vendor patch in
# apply_source_patches.sh). Which one a package sees depends on whether find_package(yaml-cpp) has run
# yet -- so a patch that rewrites a link line to ${YAML_CPP_LIBRARIES} is a coin flip.
# nebula_velodyne_common lost that flip: autoware_package() runs find_package(yaml-cpp) at line 5,
# so by line 18 the variable held the target name, and the link failed with
#   Target "nebula_velodyne_common" links to: yaml-cpp::yaml-cpp
#   but the target was not found
# Nothing else ever assigns CI_YAML_CPP_LIB, so a rewrite pointed at it always gets the absolute path
# -- which links locally AND exports cleanly to consumers (a fabricated target name does not).
set(CI_YAML_CPP_LIB "${YAML_CPP_PREFIX}/lib/libyaml-cpp.dylib"
    CACHE FILEPATH "Absolute path to the vendored yaml-cpp (never overwritten by find_package)")

# Make headers visible globally (optional)
# SocketCAN headers for macOS. The directory holds nothing but linux/can.h, linux/can/raw.h and
# linux/sockios.h, and macOS has no system "linux" include directory at all, so this cannot shadow
# anything; a package that does not include those headers never sees it. ci/macos/can-shim/README.md
# says what it does and does not provide -- in short, CAN code compiles, but cannot open a bus.
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/../ci/macos/can-shim/include/linux/can.h")
  include_directories(SYSTEM "${CMAKE_CURRENT_LIST_DIR}/../ci/macos/can-shim/include")
endif()

include_directories(${YAML_CPP_INCLUDE_DIRS})

# Backward ROS
# On macOS, do NOT add Linux-only flags
set(CMAKE_EXE_LINKER_FLAGS "${backward_ros_full_path_LIBRARIES} ${CMAKE_EXE_LINKER_FLAGS}" CACHE STRING "Linker flags" FORCE)

# Optimization flags
if(CMAKE_BUILD_TYPE STREQUAL "Release")
  add_compile_options(-O3 -march=native)
endif()


# Suppress treating warnings as errors
string(REPLACE "-Werror" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
string(REPLACE "-Werror" "" CMAKE_C_FLAGS "${CMAKE_C_FLAGS}")

# 2. Force the new, modified flags into the CMake cache
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}" CACHE STRING "Modified CXX flags without -Werror" FORCE)
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS}" CACHE STRING "Modified C flags without -Werror" FORCE)

# Ruckig/MoveIt fix: Undefine the macro that causes linking errors with Ruckig Community Edition
set(BUILD_CLOUD_CLIENT OFF CACHE BOOL "Disable cloud client")

# Suppress warning as errors
add_compile_options(
        -Wno-error=unused-command-line-argument
        # sophus/common.hpp uses ", ##__VA_ARGS__" in SOPHUS_ENSURE; clang calls that a GNU
        # extension and the kobuki packages compile with -Werror, so it is fatal there
        -Wno-error=gnu-zero-variadic-macro-arguments
        # Menge (menge_vendor) still declares throw() specifications, removed in C++17
        -Wno-error=dynamic-exception-spec
        -Wno-error=pessimizing-move
        -Wno-error=unused-variable
        -Wno-error=unused-parameter
        -Wno-error=unused-but-set-variable
        -Wno-error=shadow 
        -Wno-error=shadow-field
        -Wno-error=deprecated-dynamic-exception-spec
        -Wno-error=inconsistent-missing-override
        -Wno-error=format-security
        -Wno-error=overloaded-virtual
        -Wno-error=deprecated-builtins
        -Wno-error=deprecated-declarations
        -Wno-error=deprecated-copy-with-dtor
        -Wno-error=deprecated-copy-with-user-provided-dtor
        -Wno-error=unused-lambda-capture
        -Wno-error=unused-private-field
        -Wno-error=sign-conversion
        -Wno-error=format
        -Wno-error=missing-template-arg-list-after-template-kw
        -Wno-error=deprecated-literal-operator
        -Wno-error=thread-safety-analysis
        # ci-utf8: urg_c and other Shift-JIS-encoded sources emit -Winvalid-utf8 warnings that dump raw
        # invalid bytes into the build log, crashing the GitHub runner's UTF-8 log writer
        # (System.IO.IOException: Illegal byte sequence) and failing the whole job. Suppress the warning.
        -Wno-invalid-utf8
        -Wno-thread-safety-analysis
 )

# macOS specific linker
set(CMAKE_MACOSX_RPATH ON)

# Thread config
set(CMAKE_THREAD_LIBS_INIT "-lpthread")
set(CMAKE_HAVE_THREADS_LIBRARY 1)
set(CMAKE_USE_WIN32_THREADS_INIT 0)
set(CMAKE_USE_PTHREADS_INIT 1)
set(THREADS_PREFER_PTHREAD_FLAG ON)

# Asio FastDDS fix
set(THIRDPARTY_Asio ON CACHE BOOL "Allow Thirdparty Asio" FORCE)

# OpenMP for Apple Clang
set(OpenMP_INCLUDE_DIR "/opt/homebrew/opt/libomp/include")
set(OpenMP_LIB_DIR "/opt/homebrew/opt/libomp/lib")

# Tell FindOpenMP where libomp is
include_directories(SYSTEM "${OpenMP_INCLUDE_DIR}")
set(OpenMP_CXX_LIB_NAMES "omp" CACHE STRING "")
set(OpenMP_C_LIB_NAMES "omp" CACHE STRING "")

# Provide flags ONLY to FindOpenMP (not global)
set(OpenMP_CXX_FLAGS "-Xclang -fopenmp" CACHE STRING "")
set(OpenMP_C_FLAGS   "-Xclang -fopenmp" CACHE STRING "")

# Provide the actual library file for FindOpenMP
set(OpenMP_omp_LIBRARY "${OpenMP_LIB_DIR}/libomp.dylib" CACHE STRING "")

# Create imported target so packages that call find_package(OpenMP)
# receive correct includes + libs
if (NOT TARGET OpenMP::OpenMP_CXX)
    add_library(OpenMP::OpenMP_CXX INTERFACE IMPORTED)
    set_target_properties(OpenMP::OpenMP_CXX PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES "${OpenMP_INCLUDE_DIR}"
        INTERFACE_LINK_LIBRARIES "-L${OpenMP_LIB_DIR};-lomp"
        INTERFACE_COMPILE_OPTIONS "-Xclang;-fopenmp"
    )
endif()

# macOS provides LAPACK and BLAS inside Accelerate framework
set(BLAS_LIBRARIES "-framework Accelerate" CACHE STRING "BLAS libraries")
set(LAPACK_LIBRARIES "-framework Accelerate" CACHE STRING "LAPACK libraries")

# Google Benchmark paths (Homebrew)
set(CMAKE_PREFIX_PATH "/opt/homebrew/opt/google-benchmark;${CMAKE_PREFIX_PATH}")

#CLI
set(CLI11_INCLUDE_DIRS "/opt/homebrew/include" CACHE PATH "CLI11 include path" FORCE)
include_directories(SYSTEM ${CLI11_INCLUDE_DIRS})

# CSparse paths (Homebrew)
set(CSPARSE_INCLUDE_DIR "/opt/homebrew/include/suitesparse")
set(CSPARSE_LIBRARY "/opt/homebrew/lib/libsuitesparse.dylib")

# SuiteSparse: Ceres (built in base) requires SuiteSparse >= 7.14.0, but the linked
# /opt/homebrew/opt/suite-sparse can point at an older keg (7.12.x) at consumer time ->
# "Failed to find ... SuiteSparse: unsuitable version 7.12.3, required >= 7.14.0"
# (robot_calibration, rmf_traffic_editor). Prepend the NEWEST installed suite-sparse keg to
# CMAKE_PREFIX_PATH so find_package(SuiteSparse) resolves the >=7.14 one consistently in
# every job (also keeps base and domain shards on one version).
# PREFER THE STABLE SYMLINK. Pointing CMAKE_PREFIX_PATH at a versioned Cellar keg makes every
# recorded path version-specific, and jobs in one run provision Homebrew independently hours apart:
# humble run 35983456051 built ceres in base-1 against suite-sparse 7.14.1, base-2a then had only
# 7.14.0, and cartographer died with
#   make: *** No rule to make target '/opt/homebrew/Cellar/suite-sparse/7.14.1/lib/libspqr.dylib'
# (after the CeresConfig version-pin strip had already got it past the find_package check -- that
# fixed the version COMPARISON but not the baked-in absolute PATH). /opt/homebrew/opt/suite-sparse
# is a symlink brew keeps pointing at the current keg, so a path recorded through it stays valid in
# every job whatever version that job has. Only fall back to a versioned keg if the symlink is
# older than what Ceres needs (>= 7.14.0), which is the case this block originally existed for.
set(_ss_prefix "")
if(EXISTS "/opt/homebrew/opt/suite-sparse")
  file(REAL_PATH "/opt/homebrew/opt/suite-sparse" _ss_real)
  get_filename_component(_ss_linked_ver "${_ss_real}" NAME)
  if(_ss_linked_ver VERSION_GREATER_EQUAL 7.14.0)
    set(_ss_prefix "/opt/homebrew/opt/suite-sparse")
  endif()
endif()
if(NOT _ss_prefix)
  file(GLOB _ss_kegs "/opt/homebrew/Cellar/suite-sparse/*")
  if(_ss_kegs)
    list(SORT _ss_kegs COMPARE NATURAL)
    list(LENGTH _ss_kegs _ss_n)
    math(EXPR _ss_last "${_ss_n}-1")
    list(GET _ss_kegs ${_ss_last} _ss_prefix)
  endif()
endif()
if(_ss_prefix)
  set(CMAKE_PREFIX_PATH "${_ss_prefix};${CMAKE_PREFIX_PATH}")
endif()

# 1. Set the GDAL_CONFIG variable (often found in /opt/homebrew/bin)
set(GDAL_CONFIG_BIN "/opt/homebrew/bin/gdal-config" CACHE FILEPATH "Path to Homebrew gdal-config utility." FORCE)

# 2. Add it as an environment variable (often required by CMake's FindGDAL)
set(ENV{GDAL_CONFIG} ${GDAL_CONFIG_BIN})

# 3. Add the Homebrew prefix for general finding (if not already there)
set(CMAKE_PREFIX_PATH 
    "/opt/homebrew/opt/gdal;${CMAKE_PREFIX_PATH}" CACHE STRING "Prefix paths" FORCE)
    
#livox_ros_driver2
set(PCL_ALL_IN_ONE_INSTALLER OFF CACHE BOOL "Disable bundled Boost" FORCE)
set(ROS_EDITION "ROS2" CACHE STRING "ROS edition")
set(ROS_VERSION "2" CACHE STRING "ROS Version")
set(KILTED_ROS "${CI_DISTRO}" CACHE STRING "ROS 2 ${CI_DISTRO}")
set(ROS_DISTRO "${CI_DISTRO}" CACHE STRING "ROS 2 Distro")
# webots_ros2_driver: runners have no Webots.app, so let it download one
set(WEBOTS_DOWNLOAD ON CACHE BOOL "webots_ros2_driver: download Webots.app if missing")

# Qt5 path (for ROS packages)
set(Qt5_DIR "/opt/homebrew/opt/qt@5/lib/cmake/Qt5" CACHE PATH "Qt5 CMake path")
set(QT5_PREFIX "/opt/homebrew/opt/qt@5" CACHE PATH "Qt5 prefix path")

# Qt6 path (for Ignition Gazebo)
set(Qt6_DIR "/opt/homebrew/opt/qt/lib/cmake/Qt6" CACHE PATH "Qt6 CMake path")
# ncurses is keg-only (provided_by_macos), and macOS's own curses is not the wide build:
# a package that sets CURSES_NEED_NCURSES/CURSES_NEED_WIDE before find_package(Curses) gets
# "Could NOT find Curses (missing: CURSES_INCLUDE_PATH)" even though the SDK has curses.h
# (log_view, run 49231294443). Homebrew's ncurses is built --enable-widec and installs
# include/ncursesw (symlinked as include/ncurses) plus ncursesw.pc, so putting the keg on the
# prefix path is all FindCurses needs. EXISTS-guarded: without the formula nothing changes.
if(EXISTS "/opt/homebrew/opt/ncurses/include")
  set(CMAKE_PREFIX_PATH "/opt/homebrew/opt/ncurses;${CMAKE_PREFIX_PATH}"
      CACHE PATH "keg-only ncurses (wide build) for CURSES_NEED_WIDE consumers" FORCE)
endif()

set(QT6_PREFIX "/opt/homebrew/opt/qt" CACHE PATH "Qt6 prefix path")

# ci-qt6-keg: Homebrew MODULARISED Qt6 at 6.12.0, with two consequences.
#  1. The Qt6 configs reached through the `qt` paths above are symlinks into the *linked*
#     prefix (/opt/homebrew/opt/qt/lib/cmake/Qt6 -> /opt/homebrew/lib/cmake/Qt6, whose
#     Qt6Core/Qt6Network/Qt6Widgets entries point into Cellar/qtbase). So `brew unlink
#     qtbase` -- which base-1/base-2a/base-2b/domains already run -- silently deletes them
#     and breaks every explicit find_package(Qt6). The promise in the comment below that
#     "Qt6 stays reachable via the Qt6_DIR cache var" stopped holding when that unlink landed.
#  2. qtbase now links a top-level include/QtCore, include/QtNetwork, ... whose forwarding
#     headers redirect with `#include <QtNetwork/qformdatabuilder.h>`. Under the ubiquitous
#     -I/opt/homebrew/include that resolves back to ITSELF -> "#include nested too deeply",
#     which killed gz-sim8 (humble run 40189605776, jazzy 40189607431) and with it
#     ros_gz_sim, gz_ros2_control and 17 cascaded packages. The cure is `brew unlink qtbase`
#     in the gz job; THIS block is what makes that unlink survivable.
# Point Qt6 at the KEGS (/opt/homebrew/opt/...), which survive `brew unlink`.
# QT_ADDITIONAL_PACKAGES_PREFIX_PATH is Qt's own split-install variable and is NOT consulted
# by find_package(QT NAMES Qt6 Qt5), so the Qt5-first contract below is untouched.
# Compile-tested locally on this macOS 27 box against brew qtbase 6.11.2 + qt@5 5.15.19 with
# cmake probe projects (scratchpad/qt2), /opt/homebrew excluded to simulate the unlink:
#   find_package(QT NAMES Qt6 Qt5 COMPONENTS Core)              -> Qt5 5.15.19   (unchanged)
#   find_package(Qt6 COMPONENTS Core Network Quick Qml Widgets) -> FOUND 6.11.2, Quick=1
#   find_package(Qt5 COMPONENTS Core Widgets)                   -> FOUND 5.15.19
#   Qt6::Network INTERFACE_INCLUDE_DIRECTORIES
#        -> /opt/homebrew/opt/qtbase/lib/QtNetwork.framework/Headers   (the real headers,
#           NOT /opt/homebrew/include -> the self-include loop cannot form)
# Pinning Qt6_DIR to the qtbase keg ALONE gives Qt6_FOUND=0 because Quick/Qml live in
# qtdeclarative; hence the sibling-keg list. EXISTS-guarded throughout, so a pre-6.12 layout
# simply keeps the `qt` paths set above.
if(EXISTS "/opt/homebrew/opt/qtbase/lib/cmake/Qt6")
  set(QT6_PREFIX "/opt/homebrew/opt/qtbase" CACHE PATH "Qt6 prefix path" FORCE)
  set(Qt6_DIR "/opt/homebrew/opt/qtbase/lib/cmake/Qt6" CACHE PATH "Qt6 CMake path" FORCE)
  set(_ci_qt6_kegs "")
  # ci-qt6-scxml: Qt6StateMachine lives in the qtscxml keg (Qt moved QtStateMachine into the
  # qtscxml repo in Qt 6). It is installed on the runner (brew-state of run 52956694502:
  # qtscxml 6.12.0_1) but was not on this list, so nav2_rviz_plugins' find_package(Qt6
  # COMPONENTS ... StateMachine) set Qt6_FOUND=FALSE -- "Expected Config file at
  # /opt/homebrew/opt/qtbase/lib/cmake/Qt6StateMachine/... does NOT exist".
  # Curated, not a qt* glob: /opt/homebrew/opt/qt (the full formula) also has lib/cmake, and it
  # symlinks into the LINKED prefix, which `brew unlink qtbase` deletes -- the very breakage the
  # note above describes.
  foreach(_ci_qt6_mod qtdeclarative qtsvg qtshadertools qttools qt5compat
                      qtmultimedia qtwebengine qtwebsockets qtwebchannel
                      qtserialport qtpositioning qtcharts qtimageformats
                      qtscxml)
    if(EXISTS "/opt/homebrew/opt/${_ci_qt6_mod}/lib/cmake")
      list(APPEND _ci_qt6_kegs "/opt/homebrew/opt/${_ci_qt6_mod}")
    endif()
  endforeach()
  set(QT_ADDITIONAL_PACKAGES_PREFIX_PATH "${_ci_qt6_kegs}"
      CACHE STRING "Qt6 sibling module kegs (Homebrew modularised Qt6 at 6.12.0)" FORCE)
  unset(_ci_qt6_kegs)
endif()

# navmap_rviz_plugin / rtabmap_rviz_plugins force Qt5 themselves, but a transitive
# dependency Config does find_dependency(Qt6) -> loads Qt6Gui/Qt6OpenGL -> poisons
# QT_MAJOR_VERSION=6, so their own Qt5::Core then mismatches. Disable Qt6 discovery
# for just these two so their whole configure resolves to Qt5. Scoped per-project, so
# the genuine Qt6 consumers (rviz_satellite, rviz_visual_tools, gz_gui_vendor) are
# unaffected. CMAKE_DISABLE_FIND_PACKAGE_Qt6 overrides the Qt6_DIR cache var above.
if(CI_QT_MAJOR STREQUAL "5" AND "${CMAKE_PROJECT_NAME}" MATCHES "^(navmap_rviz_plugin|rtabmap_rviz_plugins|multisensor_calibration|extrinsic_camera_lidar_calibration)$")
  set(CMAKE_DISABLE_FIND_PACKAGE_Qt6 ON CACHE BOOL "" FORCE)
endif()


# Add both Qt5 and Qt6 CMake modules to CMAKE_PREFIX_PATH
# Qt5/Qt6 mixing fix: the ROS base (rviz_common, qt_gui_cpp) is built with Qt5, but
# rviz-plugin packages do find_package(QT NAMES Qt6 Qt5) which picks Qt6 whenever Qt6 is
# on CMAKE_PREFIX_PATH -> they link Qt6::Widgets while rviz_common is Qt5 -> "INTERFACE_
# QT_MAJOR_VERSION does not agree" (octomap_rviz_plugins, rviz_2d_overlay_plugins, mapviz,
# autoware_*_rviz_plugin, ...). Keep ONLY Qt5 on CMAKE_PREFIX_PATH so the versionless
# find resolves to Qt5 (matching the base). Qt6 stays reachable for anything that does an
# explicit find_package(Qt6) via the Qt6_DIR cache var set above. Verified: with Qt5-only
# path + Qt6_DIR set, find_package(QT NAMES Qt6 Qt5) -> Qt5, and find_package(Qt6) -> FOUND.
# QT_MAJOR=6 (Lyrical/Rolling: the whole stack is Qt 6): no Qt5 at all -- not on the prefix
# path, not via Qt5_DIR -- so find_package(QT NAMES Qt6 Qt5) can only resolve to Qt6, and
# Qt6 tools come first on PATH.
if(CI_QT_MAJOR STREQUAL "6")
  unset(Qt5_DIR CACHE)
  set(CMAKE_DISABLE_FIND_PACKAGE_Qt5 ON CACHE BOOL "Qt 6 distro" FORCE)
  set(CMAKE_PREFIX_PATH "${QT6_PREFIX};${QT_ADDITIONAL_PACKAGES_PREFIX_PATH};${CMAKE_PREFIX_PATH}" CACHE PATH "Qt CMake paths" FORCE)
  # Say what Qt this configure will see. Several Qt6-distro packages failed in run
  # 49231294443 at a *Qt5* fallback (rviz_2d_overlay_plugins, polygon_rviz_plugins,
  # qml_ros2_plugin: "find_package for module Qt5 called with REQUIRED, but
  # CMAKE_DISABLE_FIND_PACKAGE_Qt5 is enabled"), which they only reach when
  # find_package(Qt6) has already failed -- and the same find succeeds under this toolchain
  # locally. Without this line there is no way to tell from a job log whether Qt6 was
  # reachable at all, so the next run records it per package.
  message(STATUS "ci-qt: major=${CI_QT_MAJOR} QT6_PREFIX=${QT6_PREFIX} Qt6_DIR=${Qt6_DIR} "
                 "extra=${QT_ADDITIONAL_PACKAGES_PREFIX_PATH}")
  set(ENV{PATH} "${QT6_PREFIX}/bin:${QT6_PREFIX}/share/qt/libexec:$ENV{PATH}")
else()
set(CMAKE_PREFIX_PATH "${QT5_PREFIX}/lib/cmake;${CMAKE_PREFIX_PATH}" CACHE PATH "Qt CMake paths" FORCE)

# Add Qt5 and Qt6 binaries to PATH (for moc, uic, rcc)
set(ENV{PATH} "${QT5_PREFIX}/bin:${QT6_PREFIX}/bin:$ENV{PATH}")  # Qt5 tools (moc/uic) first to match
endif()

# Tell CMake to look for frameworks last (helps prevent conflicts)
set(CMAKE_FIND_FRAMEWORK LAST)

# OpenGL (for Qt5Gui)
set(_GL_INCDIRS "/opt/homebrew/include" CACHE STRING "")
set(_qt5gui_OPENGL_INCLUDE_DIR "/opt/homebrew/include/GL" CACHE PATH "")
set(Qt5Gui_OPENGL_IMPLEMENTATION GL CACHE STRING "")
set(Qt5Gui_OPENGL_LIBRARIES "/opt/homebrew/lib/libGL.dylib" CACHE FILEPATH "")

# moveit_ros_perception
# Toolchain for macOS Homebrew OpenGL dependencies
set(GLEW_INCLUDE_DIR "/opt/homebrew/opt/glew/include" CACHE PATH "GLEW include directory" FORCE)
set(GLEW_LIBRARY "/opt/homebrew/opt/glew/lib/libGLEW.dylib" CACHE FILEPATH "GLEW library" FORCE)

set(GLUT_INCLUDE_DIR "/opt/homebrew/opt/freeglut/include" CACHE PATH "GLUT/FreeGLUT include directory")
set(GLUT_LIBRARY "/opt/homebrew/lib/libglut.dylib" CACHE FILEPATH "GLUT/FreeGLUT library")

set(GLEW_INCLUDE_DIRS ${GLEW_INCLUDE_DIR} CACHE INTERNAL "")
set(GLEW_LIBRARIES ${GLEW_LIBRARY} CACHE INTERNAL "")
set(GLUT_INCLUDE_DIRS ${GLUT_INCLUDE_DIR} CACHE INTERNAL "")
set(GLUT_LIBRARIES ${GLUT_LIBRARY} CACHE INTERNAL "")

set(SYSTEM_GL_INCLUDE_DIR ${GLEW_INCLUDE_DIRS} ${GLUT_INCLUDE_DIRS} CACHE INTERNAL "")
set(SYSTEM_GL_LIBRARIES ${GLEW_LIBRARIES} ${GLUT_LIBRARIES} CACHE INTERNAL "")

# macOS: link system OpenGL framework for Ogre
set(OGRE_FRAMEWORKS "-framework OpenGL")
# Pass to global linker flags for executables & shared libs
set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} ${OGRE_FRAMEWORKS}" CACHE STRING "Link OpenGL framework for Ogre" FORCE)
set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} ${OGRE_FRAMEWORKS}" CACHE STRING "Link OpenGL framework for Ogre" FORCE)

# --- Force TinyXML2 targets for Gazebo vendors (Mac/Homebrew fix) ---
if (NOT TARGET tinyxml2::tinyxml2)
    add_library(tinyxml2::tinyxml2 INTERFACE IMPORTED)
    set_target_properties(tinyxml2::tinyxml2 PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES "/opt/homebrew/include"
        INTERFACE_LINK_LIBRARIES "/opt/homebrew/lib/libtinyxml2.dylib"
    )
endif()

if (NOT TARGET TINYXML2::TINYXML2)
    add_library(TINYXML2::TINYXML2 INTERFACE IMPORTED)
    set_target_properties(TINYXML2::TINYXML2 PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES "/opt/homebrew/include"
        INTERFACE_LINK_LIBRARIES "/opt/homebrew/lib/libtinyxml2.dylib"
    )
endif()

# --- Eigen (Homebrew) ---
# With the symlink 'sudo ln -s /opt/homebrew/opt/eigen@3/include/eigen3 /opt/homebrew/include/eigen3'
# standard discovery now works.
set(Eigen3_DIR "/opt/homebrew/opt/eigen@3/share/eigen3/cmake" CACHE PATH "" FORCE)
list(APPEND CMAKE_PREFIX_PATH "/opt/homebrew/opt/eigen@3")

# --- ICU4C (Homebrew, keg-only) ---
# cx_ros_msgs_plugin (ros-drivers/clips_executive) calls
# find_package(ICU REQUIRED COMPONENTS uc i18n). icu4c is keg-only (not
# symlinked into /opt/homebrew/{include,lib}) so CMake's bundled FindICU sees
# the pkg-config version but can't locate the actual headers/libs without an
# explicit prefix hint.
list(APPEND CMAKE_PREFIX_PATH "/opt/homebrew/opt/icu4c")

# --- Google glog (Homebrew) ---
set(GLOG_INCLUDE_DIR "/opt/homebrew/include" CACHE PATH "glog include path" FORCE)
set(GLOG_LIBRARY "/opt/homebrew/lib/libglog.dylib" CACHE FILEPATH "glog library" FORCE)

# Add include directory globally
include_directories(SYSTEM ${GLOG_INCLUDE_DIR})

# Append glog library to all targets' linker flags
# This ensures Ceres symbols (used in nav2_constrained_smoother) are found
set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} ${GLOG_LIBRARY}")
set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} ${GLOG_LIBRARY}")
set(CMAKE_MODULE_LINKER_FLAGS "${CMAKE_MODULE_LINKER_FLAGS} ${GLOG_LIBRARY}")

# --- PCL Conversions ---
WORKSPACE_PATH(PCL_CONVERSIONS_INCLUDE_DIR "ros-perception/perception_pcl/pcl_conversions/include")
# Export for downstream packages
set(pcl_conversions_INCLUDE_DIRS "${PCL_CONVERSIONS_INCLUDE_DIR}" CACHE PATH "PCL Conversions include dirs" FORCE)

# --- MoveIt Task Constructor: Prioritize internal pybind11 headers to avoid Homebrew conflicts ---
if(PROJECT_NAME STREQUAL "moveit_task_constructor_core")
    set(MTC_PYBIND_INTERNAL "${CMAKE_CURRENT_SOURCE_DIR}/python/pybind11/include")
    
    # Ensure headers exist before injecting
    if(EXISTS "${MTC_PYBIND_INTERNAL}")
        message(STATUS "Toolchain: Prioritizing internal MTC pybind11 headers")
        include_directories(BEFORE SYSTEM "${MTC_PYBIND_INTERNAL}")
        
        # Prevent FindPackage from accidentally pulling in the Homebrew version
        set(pybind11_DIR "${MTC_PYBIND_INTERNAL}" CACHE PATH "" FORCE)
        set(pybind11_FOUND TRUE)
    endif()
endif()

# Only force 'FOUND' to OFF for the vendor project itself
if(CMAKE_PROJECT_NAME STREQUAL "orocos_kdl_vendor")
    set(orocos_kdl_FOUND OFF CACHE BOOL "" FORCE)
    set(FORCE_BUILD_VENDOR_PKG ON CACHE BOOL "" FORCE)
endif()

# OpenCV (Homebrew)
set(OpenCV_DIR "/opt/homebrew/opt/opencv@4/lib/cmake/opencv4" CACHE PATH "" FORCE)
# ---------------------------------------------------------------------------
# GTSAM (borglab/gtsam @ 4.2.2) build options — macOS arm64 / colcon
# GTSAM_* vars are namespaced, so setting them unconditionally is harmless to
# every other package. These control build time, bottle portability, Eigen ABI,
# and the Homebrew oneTBB incompatibility.
# ---------------------------------------------------------------------------
set(GTSAM_BUILD_TESTS              OFF CACHE BOOL "" FORCE)  # default ON  - skip tests
set(GTSAM_BUILD_EXAMPLES_ALWAYS    OFF CACHE BOOL "" FORCE)  # default ON  - skip examples
set(GTSAM_BUILD_TIMING_ALWAYS      OFF CACHE BOOL "" FORCE)
set(GTSAM_BUILD_UNSTABLE           ON  CACHE BOOL "" FORCE)  # mola_state_estimation_smoother needs GTSAM_UNSTABLE
set(GTSAM_UNSTABLE_BUILD_PYTHON    OFF CACHE BOOL "" FORCE)
set(GTSAM_BUILD_PYTHON             OFF CACHE BOOL "" FORCE)
set(GTSAM_INSTALL_MATLAB_TOOLBOX   OFF CACHE BOOL "" FORCE)
set(GTSAM_USE_SYSTEM_EIGEN         ON  CACHE BOOL "" FORCE)  # share workspace Homebrew Eigen (avoid ABI mismatch)
set(GTSAM_WITH_TBB                 OFF CACHE BOOL "" FORCE)  # Homebrew = oneTBB removed tbb::task GTSAM 4.2 uses
set(GTSAM_BUILD_WITH_MARCH_NATIVE  OFF CACHE BOOL "" FORCE)  # keep bottle portable across Macs
# --- end GTSAM options ---

# ---------------------------------------------------------------------------
# Cartographer (ros2 branch) uses legacy unprefixed Abseil thread-safety macros
# (LOCKS_EXCLUDED / EXCLUSIVE_LOCKS_REQUIRED / GUARDED_BY) removed by newer
# Abseil. Force-include a shim mapping them to the ABSL_* equivalents.
# ---------------------------------------------------------------------------
if(CMAKE_PROJECT_NAME MATCHES "^cartographer" AND NOT CMAKE_PROJECT_NAME MATCHES "_msgs$")
  set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -include ${CMAKE_CURRENT_LIST_DIR}/cartographer_absl_compat.h")
endif()

# ---------------------------------------------------------------------------
# Lane 1b: Homebrew as a general link/search prefix (Apple Silicon)
# /opt/homebrew is NOT a default search path here, so any package emitting a
# bare -lglog / -lproj / -lgeos_c / -logg / -ltheoraenc / -lbenchmark / -lzstd
# died with "ld: library 'X' not found". Adding -L/opt/homebrew/lib once fixes
# that whole class (the per-glog full-path hack above only helped glog, and not
# for packages that emit their own -lglog like cartographer).
# Placed LAST so it captures all prior linker-flag additions and is not wiped by
# earlier CACHE...FORCE sets. Appended (not prepended) so vendored -L paths
# (boost-1.89, yaml_cpp_vendor) still win; `brew unlink` keeps conflicting kegs
# (boost, yaml-cpp, qt, orocos-kdl) out of /opt/homebrew/lib, so no clash.
# ---------------------------------------------------------------------------
list(APPEND CMAKE_PREFIX_PATH  "/opt/homebrew")
list(APPEND CMAKE_LIBRARY_PATH "/opt/homebrew/lib")
list(APPEND CMAKE_INCLUDE_PATH "/opt/homebrew/include")

# --- asio: brew asio (1.36) is too new for several consumers and is deliberately
#     `brew unlink`ed (do NOT re-link). Fast-DDS vendors asio 1.34.2 under
#     thirdparty/asio (checked out via --recursive submodules). Point CMAKE_INCLUDE_PATH
#     at it so find_path(asio.hpp) in asio_cmake_module's FindASIO (io_context) and the
#     per-package Findasio (ublox_gps, ecal, ...) resolve the vendored copy. Header-only,
#     so include-path is all that's needed; scoped to find_path (not a global -I) so it
#     doesn't shadow Fast-DDS's own relative use. ---
WORKSPACE_PATH(_FASTDDS_ASIO_INC "eProsima/Fast-DDS/thirdparty/asio/asio/include")
# ci-asio-in-prefix: a package that exports this include dir (off_highway_premium_radar)
# would hand overlays the runner's source checkout. In CI, use a copy INSIDE the install
# prefix instead, so the exported path exists in the keg and ships with it. Copied to a
# unique temp dir and renamed into place: concurrent configures never see a partial copy.
if(IS_CI AND DEFINED ENV{ROS2_PREFIX} AND EXISTS "${_FASTDDS_ASIO_INC}/asio.hpp")
  set(_ci_asio_dst "$ENV{ROS2_PREFIX}/opt/fastdds_asio/include")
  if(NOT EXISTS "${_ci_asio_dst}/asio.hpp")
    string(RANDOM LENGTH 12 _ci_rnd)
    set(_ci_asio_tmp "$ENV{ROS2_PREFIX}/opt/fastdds_asio/.tmp-${_ci_rnd}")
    file(COPY "${_FASTDDS_ASIO_INC}/" DESTINATION "${_ci_asio_tmp}")
    file(RENAME "${_ci_asio_tmp}" "${_ci_asio_dst}" RESULT _ci_asio_mv)
    if(NOT _ci_asio_mv STREQUAL "0")
      file(REMOVE_RECURSE "${_ci_asio_tmp}")     # another configure won the race
    endif()
  endif()
  if(EXISTS "${_ci_asio_dst}/asio.hpp")
    set(_FASTDDS_ASIO_INC "${_ci_asio_dst}")
  endif()
endif()
if(EXISTS "${_FASTDDS_ASIO_INC}/asio.hpp")
  list(APPEND CMAKE_INCLUDE_PATH "${_FASTDDS_ASIO_INC}")
  # ci-asio-isystem: CMAKE_INCLUDE_PATH only feeds find_path(), so it fixes the packages that
  # LOOK for asio and does nothing for a package that merely gets handed a header which
  # includes it. opensw installs include/opensw/client.h with a bare `#include <asio.hpp>`
  # (line 39) and ships no CMake config at all -- no share/opensw/cmake -- so it exports no
  # include directory, and every consumer died with
  #     /.../include/opensw/client.h:39:10: fatal error: 'asio.hpp' file not found
  # (opensw_ros, lyrical run 52956694502). Since brew asio is deliberately unlinked, nothing
  # else provides a top-level asio.hpp, so putting the vendored 1.34.2 on the include path for
  # real is the same decision this block already made -- just applied where it is needed.
  # Verified: a TU of `#include <asio.hpp>` + asio::io_context fails with the CI error
  # verbatim and compiles with -isystem on this directory. SYSTEM so asio's own warnings stay
  # out of -Werror builds, and AFTER the find_path hint so a package that vendors its own copy
  # and says so with target_include_directories still wins (target scope beats directory).
  include_directories(SYSTEM "${_FASTDDS_ASIO_INC}")
  message(STATUS "Toolchain: using Fast-DDS vendored asio 1.34.2 at ${_FASTDDS_ASIO_INC}")
endif()
link_directories(/opt/homebrew/lib)
include_directories(SYSTEM /opt/homebrew/include)

# --- openssl@3 must win over openssl@4's /opt/homebrew/include symlinks -------------------
#     Homebrew's new `openssl@4` (4.0.3) is NOT keg-only, so it links its headers into
#     /opt/homebrew/include/openssl, which the `include_directories(SYSTEM /opt/homebrew/include)`
#     above puts on EVERY compile as a directory-scope -isystem -- ahead of the target-scope
#     -isystem that OpenSSL::SSL carries from find_package(OpenSSL) (OPENSSL_ROOT_DIR=openssl@3).
#     Result: the whole workspace compiled OpenSSL 4 headers while linking OpenSSL 3 libs.
#     OpenSSL 4 removed `struct asn1_string_st` from the public ABI and made the X509
#     getters return const, so any pre-4.0 direct member access hard-errors:
#       fastrtps      -- thirdparty/asio 1.34.2 ssl/impl/rfc2818_verification.ipp:65 ff.
#                        "member access into incomplete type 'ASN1_IA5STRING'"
#       librealsense2 -- third-party/libcurl lib/vtls/openssl.c:457 ff. (same, on ASN1_INTEGER)
#     and eclipse-cyclonedds' auth plugin compiled with -Wincompatible-pointer-types-
#     discards-qualifiers warnings -- i.e. a silent 3-vs-4 header/lib skew even where it built.
#     Prepend openssl@3's include dir so headers and libs are the same OpenSSL again.
#     NOTE the argument order: it is include_directories([AFTER|BEFORE] [SYSTEM] dirs) --
#     `SYSTEM BEFORE` makes CMake treat "BEFORE" as a DIRECTORY NAME and silently APPENDS.
if(EXISTS "/opt/homebrew/opt/openssl@3/include/openssl/ssl.h")
  include_directories(BEFORE SYSTEM "/opt/homebrew/opt/openssl@3/include")
endif()
foreach(_lf CMAKE_EXE_LINKER_FLAGS CMAKE_SHARED_LINKER_FLAGS CMAKE_MODULE_LINKER_FLAGS)
  set(${_lf} "${${_lf}} -L/opt/homebrew/lib" CACHE STRING "" FORCE)
endforeach()

# ci-dead-strip-dylibs: Apple ld keeps every dylib on the link line, used or not; Ubuntu's ROS
# builds link with --as-needed, which drops the unused ones. ament hands each target whole
# ${pkg}_TARGETS lists (every typesupport of a message package, the Python ones included) and
# this toolchain adds OpenGL/glog/backward to every link above, so librclcpp ended up with 70
# direct deps and a nav2 server with 346 direct / 1000+ loaded libraries: ~140 s from exec to
# its first log line in jazzy 26.11.16.7 (keg-built and overlay-built alike). Drop dylibs the
# output references no symbol from. Plugins and typesupports loaded by name at run time are
# dlopen()ed, not linked, so nothing that is needed goes.
if(APPLE AND NOT DEFINED _CI_DEAD_STRIP_DONE)
  set(_CI_DEAD_STRIP_DONE TRUE)
  foreach(_lf CMAKE_EXE_LINKER_FLAGS CMAKE_SHARED_LINKER_FLAGS CMAKE_MODULE_LINKER_FLAGS)
    if(NOT "${${_lf}}" MATCHES "dead_strip_dylibs")
      set(${_lf} "${${_lf}} -Wl,-dead_strip_dylibs" CACHE STRING "" FORCE)
    endif()
  endforeach()
endif()

# --- Make the vendored yaml-cpp resolvable for a BARE `-lyaml-cpp` -------------------------
# yaml_cpp_vendor installs to the nested prefix install/opt/yaml_cpp_vendor/{lib,include}, which is
# not on the normal <prefix>/lib search path, so any package linking the bare name `yaml-cpp`
# (rather than the yaml-cpp::yaml-cpp target) gets a plain -lyaml-cpp with no -L and dies with
# "ld: library 'yaml-cpp' not found" -- which is why a dozen packages carry a bespoke patch.
#
# This lived above as `link_directories(...)`, which NEVER WORKED: link_directories() called from a
# toolchain file does not reach the project. Measured on CMake 4.x / Apple clang 21:
#   link_directories directly in CMakeLists.txt  -> -L emitted, links
#   link_directories in the toolchain file       -> NO -L      <-- the old line
#   link_directories via CMAKE_PROJECT_INCLUDE   -> NO -L
#   CMAKE_*_LINKER_FLAGS_INIT                    -> seeded, but this toolchain then overwrites
#                                                   CMAKE_*_LINKER_FLAGS outright (lines above)
# So use the same CACHE/FORCE append the /opt/homebrew/lib block right above uses -- the one idiom
# that demonstrably survives here -- placed after every other assignment to those variables.
#
# EXISTS-guarded: an -L to a missing directory makes ld warn on every single link, and the early
# base packages configure before yaml_cpp_vendor is installed (they do not need it).
# FIND-guarded: the toolchain is re-read on every configure and these are FORCEd cache appends,
# so without it the flag would accumulate on repeat configures of the same build tree.
set(_ci_ycpp_libdir "${ROS_WORKSPACE_INSTALL}/opt/yaml_cpp_vendor/lib")
if(EXISTS "${_ci_ycpp_libdir}")
  foreach(_lf CMAKE_EXE_LINKER_FLAGS CMAKE_SHARED_LINKER_FLAGS CMAKE_MODULE_LINKER_FLAGS)
    string(FIND "${${_lf}}" "${_ci_ycpp_libdir}" _ci_ycpp_seen)
    if(_ci_ycpp_seen EQUAL -1)
      set(${_lf} "${${_lf}} -L${_ci_ycpp_libdir}" CACHE STRING "" FORCE)
    endif()
  endforeach()
  unset(_ci_ycpp_seen)
endif()

# ---------------------------------------------------------------------------
# macOS / libc++ portability shims (Lane 4 clusters)
#  - clang errors on GCC-only warning flags (e.g. -Wmaybe-uninitialized) under
#    -Werror; ignore unknown warning options instead of failing.
#  - -Wignored-qualifiers (const on return type) is benign — don't make it fatal.
#  - glibc float/long-double math macros (M_PIf/M_PIl) are absent on macOS.
# ---------------------------------------------------------------------------
add_compile_options(-Wno-unknown-warning-option -Wno-error=ignored-qualifiers)
add_compile_definitions(M_PIf=3.14159265358979323846f
                        M_PI_2f=1.57079632679489661923f
                        M_PI_4f=0.78539816339744830962f
                        M_1_PIf=0.31830988618379067154f
                        M_2_PIf=0.63661977236758134308f
                        M_PIl=3.141592653589793238462643383279502884L)
# libc++ removed std::result_of etc. in C++20; re-enable for older third-party
# code (e.g. libcaer_driver device.cpp) instead of patching each.
add_compile_definitions(_LIBCPP_ENABLE_CXX20_REMOVED_TYPE_TRAITS)
# libc++ (Apple Clang) never ships the C++17 Parallel Algorithms / <execution> extension
# (std::execution::seq/par, std::is_execution_policy_v, the policy-taking overloads of
# std::transform/reduce/...) under the default config -- it's gated behind -fexperimental-
# library. beluga's normalize.hpp uses std::execution::seq with std::transform. Compile-
# tested (Apple clang 21.0.0): "no member 'seq'/no type 'sequenced_policy' in namespace
# 'std::execution'" without the flag; clean compile+link+run with it.
if(APPLE)
  add_compile_options(-fexperimental-library)
  # ...and at LINK too: with std::execution::par the parallel backend symbols
  # (std::__pstl::__libdispatch::__dispatch_apply / __partition_chunks) live in
  # libc++experimental, which the clang driver only links when -fexperimental-library is on the
  # LINK line. add_compile_options alone leaves them undefined at link (beluga_amcl's amcl nodes
  # instantiate par-using beluga templates -> "Undefined symbols ... __pstl::__libdispatch...").
  add_link_options(-fexperimental-library)
endif()
# std::codecvt_utf8_utf16 (rosidl_runtime_cpp/traits.hpp:132) is _LIBCPP_DEPRECATED_IN_CXX17;
# autoware & others compile with -Werror and re-add it AFTER the toolchain's
# -Wno-error=deprecated-declarations (order loses), so the deprecation escalates to an error.
# Disable libc++ deprecation warnings at the source so -Werror has nothing to escalate.
# Compile-tested: reproduces the 6 deprecated-errors without it; clean with it, under -Werror.
add_compile_definitions(_LIBCPP_DISABLE_DEPRECATION_WARNINGS)
# Linux termios high-baud constants absent on macOS (it caps standard names at B230400 and
# uses IOSSIOSPEED for the rest). Define the numeric values so serial drivers compile
# (ess_imu_driver2, rosbot_mavlink_bridge, …); they aren't run on macOS CI. macOS defines
# none of these, so no redefinition clash.
add_compile_definitions(B460800=460800 B500000=500000 B921600=921600
                        B1000000=1000000 B1152000=1152000 B1500000=1500000
                        B2000000=2000000 B2500000=2500000 B3000000=3000000)

# Force-include a macOS-compat shim (glibc endian.h funcs htole*/le*toh/be*, SOCK_CLOEXEC) so
# ports needing them don't each require an #ifdef. APPLE-only; no-op on Linux. Compile-tested.
if(APPLE)
  add_compile_options(-include "${CMAKE_CURRENT_LIST_DIR}/macos_compat.h")
endif()

# --- Per-project hook ---------------------------------------------------------------
# CMAKE_PROJECT_INCLUDE is read at the END of every project() call, i.e. after language
# detection, which is the only point where CMAKE_<LANG>_IMPLICIT_INCLUDE_DIRECTORIES can
# be extended without the compiler-detection step overwriting it again. See
# cmake/project_include.cmake for what it does (stripping the SDK's usr/include from the
# generated compile lines, which otherwise shadows libc++'s headers).
set(CMAKE_PROJECT_INCLUDE "${CMAKE_CURRENT_LIST_DIR}/project_include.cmake"
    CACHE FILEPATH "Workspace-wide per-project CMake hook")

# CMake 4 removed compatibility with cmake_minimum_required(VERSION < 3.5) and stops at the first
# line of such a project. Same floor as the other branches. On this branch it turns nine hard
# errors into deprecation warnings, though it clears no entry on its own: seven of those nine turn
# out to be ROS 1 packages (see the skip-list note), and acado_vendor then trips its own
# CMAKE_POLICY call.
set(CMAKE_POLICY_VERSION_MINIMUM 3.5 CACHE STRING "Floor for projects predating CMake 3.5")
