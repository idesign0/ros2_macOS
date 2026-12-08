# Injected into EVERY project() via CMAKE_PROJECT_INCLUDE (set in toolchain.cmake).
# Runs after the compiler is detected, so it can adjust per-language settings that
# the compiler-detection step would otherwise overwrite.

# --- Keep the C SDK's usr/include off the compile line -------------------------------
# Some exported ROS configs drag the macOS SDK's C include dir into their interface
# include dirs -- the classic offender is FindCURL, which on macOS resolves
# CURL_INCLUDE_DIRS to ${CMAKE_OSX_SYSROOT}/usr/include and gets re-exported through
# resource_retriever -> rviz_common -> every rviz plugin. CMake then emits it as
# `-isystem ${SDK}/usr/include`, which is searched BEFORE libc++'s own headers, so
# <cstddef>/<cstdlib>/<cmath> pick up the C SDK copies and libc++ stops working:
#   "<cstddef> tried including <stddef.h> but didn't find libc++'s <stddef.h> ...
#    The header search paths should contain the C++ Standard Library headers before
#    any C Standard Library" (cartographer_rviz's Qt AUTOMOC TU).
# Force-including <cstdlib>/<cmath> cannot fix it -- the forced includes hit the same
# poisoned search path. Listing the directory as an IMPLICIT include dir makes CMake
# OMIT it from the generated compile lines (the same mechanism that keeps /usr/include
# off them), while the compiler still finds those headers through its own defaults.
if(APPLE)
  foreach(_ci_lang C CXX OBJC OBJCXX)
    list(APPEND CMAKE_${_ci_lang}_IMPLICIT_INCLUDE_DIRECTORIES
      "${CMAKE_OSX_SYSROOT}/usr/include" "/usr/include")
    list(REMOVE_DUPLICATES CMAKE_${_ci_lang}_IMPLICIT_INCLUDE_DIRECTORIES)
  endforeach()
  unset(_ci_lang)
endif()

# --- ci-vtk-qt6-stub: Qt5 projects with Qt6 discovery disabled can still load brew VTK ---
# toolchain.cmake sets CMAKE_DISABLE_FIND_PACKAGE_Qt6 for a few Qt5 rviz plugins (navmap_rviz_plugin
# ...) so a transitive find_dependency(Qt6) cannot flip them to Qt6. But Homebrew's VTK 9.7 is
# built with Qt6: VTK-targets.cmake names Qt6::{Gui,OpenGL,OpenGLWidgets,Qml,Quick,Sql,Widgets}
# in its GUI modules' link interfaces and errors out when they are missing ("The link interface
# of target VTK::GUISupportQt contains: Qt6::OpenGL but the target was not found"). PCL looks VTK
# up QUIET, so the visible failure is PCLConfig's "visualization is required but vtk was not
# found" (navmap_rviz_plugin via navmap_ros, kilted-python 47522811335). These projects never link
# VTK's Qt modules; empty placeholder targets let VTK's config load. A project that did link one
# would fail at link time with undefined Qt6 symbols, not silently.
if(CMAKE_DISABLE_FIND_PACKAGE_Qt6)
  # ci-vtk-qt6-found: PCL 1.15.1_9 (Homebrew, rebuilt 2026-11-26 for VTK 9.7.2_1) adds
  # GUISupportQt to the VTK components it requests, so VTK's own module lookup now runs
  # find_package(Qt6 COMPONENTS Widgets) and drops the component (VTK_FOUND false ->
  # "visualization is required but vtk was not found") when Qt6 discovery is disabled.
  # A disabled find_package leaves a preset <Pkg>_FOUND alone, so preset it: VTK accepts the
  # module, its link interface resolves to the placeholders below, and the project's own
  # Qt5 lookup is untouched (these projects pick Qt5 explicitly and never read Qt6_FOUND).
  set(Qt6_FOUND TRUE)
  foreach(_ci_q6 Gui OpenGL OpenGLWidgets Qml Quick Sql Widgets)
    if(NOT TARGET Qt6::${_ci_q6})
      add_library(Qt6::${_ci_q6} INTERFACE IMPORTED GLOBAL)
    endif()
  endforeach()
  unset(_ci_q6)
endif()
