# ci-boost-python314: versioned python314 component.
# Vendored first: this Boost 1.89 ships libboost_python314 (built against Homebrew python@3.14,
# for Lyrical/Rolling), so python314 is the vendored library the same way python311 is.
# Without it (branches that predate it), fall back to Homebrew's boost-python3 dylib, as before.
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/../../libboost_python314.dylib")
  if(NOT DEFINED Boost_PYTHON_VERSION)
    set(Boost_PYTHON_VERSION 3.14)
  endif()
  include("${CMAKE_CURRENT_LIST_DIR}/../boost_python-1.89.0/boost_python-config.cmake")
  if(TARGET Boost::python AND NOT TARGET Boost::python314)
    add_library(Boost::python314 INTERFACE IMPORTED)
    set_target_properties(Boost::python314 PROPERTIES INTERFACE_LINK_LIBRARIES Boost::python)
  endif()
elseif(NOT TARGET Boost::python314)
  add_library(Boost::python314 INTERFACE IMPORTED)
  set_target_properties(Boost::python314 PROPERTIES
    INTERFACE_LINK_LIBRARIES "/opt/homebrew/opt/boost-python3/lib/libboost_python314.dylib"
    INTERFACE_INCLUDE_DIRECTORIES "/opt/homebrew/opt/boost/include")
endif()

set(boost_python314_FOUND FALSE)
if(TARGET Boost::python314)
  set(boost_python314_FOUND TRUE)
endif()
