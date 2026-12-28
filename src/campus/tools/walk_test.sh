#!/bin/sh
# Builds and runs the walk test. Exits non-zero if the camera can clip into anything.
set -e
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
bin="${TMPDIR:-/tmp}/campus_walk_test"
${CXX:-clang++} -std=c++17 -O2 -I"$here/stubs" -I"$root/src" \
  "$here/walk_test.cpp" "$here/../campus.cpp" "$here/../props.cpp" "$here/../landmarks.cpp" "$here/../life.cpp" "$here/../model.cpp" "$here/../env.cpp" -o "$bin" -lpthread
exec "$bin"
