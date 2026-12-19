#!/bin/sh
set -eu

root=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
command=build
case "${1:-}" in
    build|generate|test) command=$1; shift ;;
esac
configuration=${1:-Debug}
if [ "$#" -gt 0 ]; then shift; fi
build_dir=${GORILLA_BUILD_DIR:-"$root/build/$configuration"}

if [ -z "${CMAKE_GENERATOR:-}" ] && [ ! -f "$build_dir/CMakeCache.txt" ] && command -v ninja >/dev/null 2>&1; then
    CMAKE_GENERATOR=Ninja
    export CMAKE_GENERATOR
fi

cmake -S "$root" -B "$build_dir" \
    -DCMAKE_BUILD_TYPE="$configuration" -DCMAKE_INSTALL_PREFIX="$root/install" "$@"
case "$command" in
    generate) ;;
    build) cmake --build "$build_dir" --config "$configuration" ;;
    test)
        cmake --build "$build_dir" --config "$configuration" --target unit-tests
        ctest --test-dir "$build_dir" --build-config "$configuration" --output-on-failure
        ;;
esac
