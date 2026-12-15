#!/usr/bin/env bash
# Repair Homebrew bottles that baked an absolute, now-absent macOS SDK path.
#
# A bottle built on a runner with one Xcode records paths like
#   /Library/Developer/CommandLineTools/SDKs/MacOSX15.sdk/usr/lib/libm.tbd
# in its exported CMake targets. On a machine whose Xcode no longer ships that SDK the path
# does not exist, and every consumer dies at LINK time with a message that names neither the
# bottle nor the SDK:
#   make: *** No rule to make target '.../MacOSX15.sdk/usr/lib/libm.tbd',
#         needed by 'libmoveit_collision_detection_fcl.2.15.3.dylib'.  Stop.
# Found on 2026-12-15 in assimp@5 (libz), libccd (libm) and libtins (libpcap) -- libccd is
# fcl's dependency, so it reaches moveit_core, and from there most of the MoveIt stack.
#
# Nothing is gained by keeping the absolute path: these are the system stub libraries, and
# the plain name resolves against whatever SDK the compiler is actually using. Only paths
# that do NOT exist are rewritten, so a current SDK reference is left exactly as it is.
set -u
pat='/SDKs/MacOSX[0-9.]*\.sdk/usr/lib/lib[A-Za-z0-9_]+\.tbd'
changed=0
# One grep pass picks the few files that mention an SDK stub path; walking the whole Cellar
# file by file takes over ten minutes, this takes seconds.
roots=/opt/homebrew/Cellar
# The workspace's own install tree too: ament_cmake_export_libraries records whatever
# find_library returned, so a package that found curl or m through the SDK exports the
# runner's SDK path to every overlay consumer of the shipped keg. Seen on lyrical in
# share/email/cmake/ament_cmake_export_libraries-extras.cmake (libcurl.tbd).
[ -n "${ROS2_PREFIX:-}" ] && [ -d "${ROS2_PREFIX:-}" ] && roots="$roots $ROS2_PREFIX"
for f in $(grep -rlE "$pat" --include='*.cmake' --include='*.pc' $roots 2>/dev/null); do
  hit=0
  for p in $(grep -oE "/[^\";[:space:]]*$pat" "$f" | sort -u); do
    [ -e "$p" ] && continue          # a path that still exists is left exactly as it is
    lib=$(basename "$p" .tbd); lib=${lib#lib}
    perl -pi -e "s#\Q$p\E#$lib#g" "$f" && hit=1
    echo "  ${f#/opt/homebrew/Cellar/}: $(basename "$p") -> $lib"
  done
  changed=$((changed + hit))
done
echo "stale-SDK repair: rewrote $changed file(s)"
