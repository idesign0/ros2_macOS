#!/usr/bin/env bash
# build_boost.sh <boost source> <prefix> <work dir> [python versions...]
#
# Builds the workspace Boost from the boostorg/boost superproject (the ros-commondep/boost_vendor/boost
# submodule, all library submodules checked out) into <prefix>, the same way the tree that
# used to be committed as ros-commondep/boost-1.89 was made:
#
#   1. b2, shared: every compiled library except MPI / graph_parallel, plus Boost's b2
#      CMake configs (boost_<lib>-1.89.0/ with libboost_<lib>-variant-shared.cmake).
#   2. b2, Boost.Python + Boost.NumPy once per Python version (python311, python314, ...).
#   3. Boost's own CMake build, static (BUILD_SHARED_LIBS=OFF, no Python) into a staging
#      prefix: its .a files, and its per-library CMake packages -- header-only libraries
#      included, which b2 does not generate. Where a package of that name already came from
#      b2, the CMake one is installed beside it as boost_<lib>-1.89.0-static.
#   4. overlay/ on top: hand-written component wrappers (python311/numpy311/...).
#
# The source tree is never written to: b2 builds in <work dir>/b2, CMake in <work dir>/cmake.
set -euo pipefail

SRC="$(cd "${1:?usage: build_boost.sh <src> <prefix> <work> [pythons...]}" && pwd)"
PREFIX="${2:?prefix}"; WORK="${3:?work dir}"; shift 3
PYTHONS=("$@"); [ ${#PYTHONS[@]} -gt 0 ] || PYTHONS=(3.11)
HERE="$(cd "$(dirname "$0")" && pwd)"
JOBS="${BOOST_JOBS:-$(/usr/sbin/sysctl -n hw.ncpu)}"
mkdir -p "$PREFIX" "$WORK"

[ -f "$SRC/bootstrap.sh" ] && [ -f "$SRC/libs/system/include/boost/system.hpp" ] \
  || { echo "::error::boost_vendor: $SRC is not a boostorg/boost checkout with its library submodules"; exit 1; }

# --- b2 itself, built out of tree (bootstrap writes b2 + project-config.jam into the source dir,
#     so run it on a copy of tools/build only) ---
B2DIR="$WORK/b2-engine"
if [ ! -x "$B2DIR/b2" ]; then
  rm -rf "$B2DIR"; mkdir -p "$B2DIR"; cp -R "$SRC/tools/build/." "$B2DIR/"
  ( cd "$B2DIR" && ./bootstrap.sh > "$WORK/b2-bootstrap.log" 2>&1 ) || { cat "$WORK/b2-bootstrap.log"; exit 1; }
fi
B2="$B2DIR/b2"

CFG="$WORK/user-config.jam"; echo "using clang ;" > "$CFG"
for v in "${PYTHONS[@]}"; do
  exe="/opt/homebrew/opt/python@${v}/bin/python${v}"
  root="/opt/homebrew/opt/python@${v}/Frameworks/Python.framework/Versions/${v}"
  [ -x "$exe" ] || { echo "::error::boost_vendor: python@${v} is not installed ($exe)"; exit 1; }
  # numpy only for building Boost.NumPy, into a private dir (never into the interpreter)
  [ -d "$WORK/np${v}/numpy" ] || "$exe" -m pip install -q --disable-pip-version-check --target "$WORK/np${v}" numpy
  echo "using python : ${v} : ${exe} : ${root}/include/python${v} : ${root}/lib ;" >> "$CFG"
done

COMMON=(--user-config="$CFG" --layout=system --prefix="$PREFIX" --build-dir="$WORK/b2" -j"$JOBS"
        toolset=clang variant=release threading=multi address-model=64 link=shared,static
        cxxflags="-std=c++17"
        # __FILE__ (BOOST_ASSERT / throw locations: log, log_setup, process, url) would carry the
        # runner's source checkout into the dylibs; map it to a relative path, as the workspace
        # toolchain's -ffile-prefix-map does for every other package.
        cflags="-ffile-prefix-map=$SRC/=" cxxflags="-ffile-prefix-map=$SRC/="
        # room to rewrite install names / rpaths when packaging (the committed copy lacked it,
        # hence the rpath entries for five of its dylibs in keg-paths-allow.txt)
        linkflags="-headerpad_max_install_names")

cd "$SRC"
echo "boost_vendor: b2 shared + static libraries"
# MPI / graph_parallel: no `using mpi`, so b2 builds nothing for them but still installs
# their CMake configs, as the committed tree has.
"$B2" "${COMMON[@]}" --without-python install \
  > "$WORK/b2-main.log" 2>&1 || { tail -40 "$WORK/b2-main.log"; echo "::error::boost_vendor: b2 failed"; exit 1; }
for v in "${PYTHONS[@]}"; do
  echo "boost_vendor: b2 Boost.Python ${v}"
  PYTHONPATH="$WORK/np${v}" "$B2" "${COMMON[@]}" --with-python python="$v" install \
    > "$WORK/b2-py${v}.log" 2>&1 || { tail -40 "$WORK/b2-py${v}.log"; echo "::error::boost_vendor: Boost.Python ${v} failed"; exit 1; }
done

echo "boost_vendor: CMake static libraries + per-library CMake packages"
STAGE="$WORK/cmake-stage"; rm -rf "$STAGE"
# CMake >= 4.5 rejects Boost.Locale <= 1.92's source_group(TREE include/boost/locale ...) because
# its file list also holds include/boost/locale.hpp ("is not a prefix of file"; boostorg/boost#1162,
# fixed upstream by boostorg/locale f51b58cd3). Configure from a copy-on-write clone (APFS, near-free)
# with that one upstream line applied, so the submodule itself stays untouched; skipped once the
# Boost in the submodule carries the fix.
CSRC="$SRC"
LOC=libs/locale/CMakeLists.txt
if [ -f "$SRC/$LOC" ] && ! grep -q 'REMOVE_ITEM sources_inc' "$SRC/$LOC"; then
  CSRC="$WORK/cmake-src"; rm -rf "$CSRC"
  cp -cR "$SRC" "$CSRC" 2>/dev/null || { rm -rf "$CSRC"; rsync -a --exclude .git "$SRC/" "$CSRC/"; }
  chmod u+w "$CSRC/$LOC"
  /usr/bin/sed -i '' 's|^list(FILTER sources_inc EXCLUDE REGEX "^src/")$|&\
list(REMOVE_ITEM sources_inc "${CMAKE_CURRENT_SOURCE_DIR}/include/boost/locale.hpp")|' "$CSRC/$LOC"
  grep -q 'REMOVE_ITEM sources_inc' "$CSRC/$LOC" \
    || { echo "::error::boost_vendor: could not apply the Boost.Locale CMake 4.5 fix to $LOC"; exit 1; }
fi
cmake -S "$CSRC" -B "$WORK/cmake" -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF \
      -DBOOST_ENABLE_PYTHON=OFF -DBOOST_ENABLE_MPI=OFF -DBOOST_INSTALL_LAYOUT=system \
      -DBOOST_INSTALL_CMAKEDIR=lib/cmake -DBUILD_TESTING=OFF -DCMAKE_INSTALL_PREFIX="$STAGE" \
      -DCMAKE_C_FLAGS="-ffile-prefix-map=$CSRC/=" -DCMAKE_CXX_FLAGS="-ffile-prefix-map=$CSRC/=" \
      > "$WORK/cmake-configure.log" 2>&1 || { tail -40 "$WORK/cmake-configure.log"; exit 1; }
cmake --build "$WORK/cmake" -j"$JOBS" > "$WORK/cmake-build.log" 2>&1 || { tail -40 "$WORK/cmake-build.log"; exit 1; }
cmake --install "$WORK/cmake" > "$WORK/cmake-install.log" 2>&1 || { tail -40 "$WORK/cmake-install.log"; exit 1; }

# static archives: the CMake build's replace b2's where both exist (as in the committed tree);
# b2's stay for the ones CMake does not build (regex, python<NN>, numpy<NN>, math_*).
cp -p "$STAGE"/lib/*.a "$PREFIX/lib/"
# CMake packages, merged the way the committed tree was: Boost's CMake build names its
# compiled-library packages boost_<lib>-1.89.0-static itself, so those never clash. In a folder
# both builds write (Boost-1.89.0, boost_headers, boost_exception, boost_regex, ...) b2's files
# stay and CMake only adds what b2 lacks (the -targets.cmake files) -- except BoostConfig.cmake,
# where the CMake build's newer one (2019, 2023) is the one in use.
for d in "$STAGE"/lib/cmake/*; do
  n="$(basename "$d")"
  mkdir -p "$PREFIX/lib/cmake/$n"
  rsync -a --ignore-existing "$d/" "$PREFIX/lib/cmake/$n/"
done
cp -p "$STAGE/lib/cmake/Boost-${BOOST_VER:-1.89.0}/BoostConfig.cmake" "$PREFIX/lib/cmake/Boost-${BOOST_VER:-1.89.0}/BoostConfig.cmake"
# Complete boost/ trees: b2 and CMake install headers only; the committed tree had every file
# of each library's include/boost (pool's .m4 generators, .natvis, *_gdb.py, ...).
for inc in "$SRC"/libs/*/include "$SRC"/libs/*/*/include; do
  if [ -d "$inc/boost" ]; then rsync -a --ignore-existing "$inc/boost/" "$PREFIX/include/boost/"; fi
done
# share/ (boost_predef) and any header the CMake install has that b2 did not
if [ -d "$STAGE/share" ]; then rsync -a --ignore-existing "$STAGE/share/" "$PREFIX/share/"; fi

[ -d "$HERE/overlay" ] && cp -R "$HERE/overlay/." "$PREFIX/"
echo "boost_vendor: $(ls "$PREFIX"/lib/*.dylib | wc -l | tr -d ' ') dylibs, $(ls "$PREFIX"/lib/*.a | wc -l | tr -d ' ') archives -> $PREFIX"
