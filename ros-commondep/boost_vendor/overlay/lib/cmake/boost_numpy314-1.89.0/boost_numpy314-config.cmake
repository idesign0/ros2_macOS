# ci-boost-python314: versioned numpy314 component.
# Vendored first: this Boost 1.89 ships libboost_numpy314 (built against Homebrew python@3.14,
# for Lyrical/Rolling), so numpy314 is the vendored library the same way numpy311 is.
# Without it (branches that predate it), fall back to Homebrew's boost-python3 dylib, as before.
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/../../libboost_numpy314.dylib")
  if(NOT DEFINED Boost_PYTHON_VERSION)
    set(Boost_PYTHON_VERSION 3.14)
  endif()
  include("${CMAKE_CURRENT_LIST_DIR}/../boost_numpy-1.89.0/boost_numpy-config.cmake")
  if(TARGET Boost::numpy AND NOT TARGET Boost::numpy314)
    add_library(Boost::numpy314 INTERFACE IMPORTED)
    set_target_properties(Boost::numpy314 PROPERTIES INTERFACE_LINK_LIBRARIES Boost::numpy)
  endif()
elseif(NOT TARGET Boost::numpy314)
  add_library(Boost::numpy314 INTERFACE IMPORTED)
  set_target_properties(Boost::numpy314 PROPERTIES
    INTERFACE_LINK_LIBRARIES "/opt/homebrew/opt/boost-python3/lib/libboost_numpy314.dylib"
    INTERFACE_INCLUDE_DIRECTORIES "/opt/homebrew/opt/boost/include")
endif()

set(boost_numpy314_FOUND FALSE)
if(TARGET Boost::numpy314)
  set(boost_numpy314_FOUND TRUE)
endif()
