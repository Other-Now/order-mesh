#!/usr/bin/env bash
# Configure + build. On the dev box Boost and gRPC/protobuf were unpacked without sudo into
# ~/tg-deps/root and ~/om-deps/root; elsewhere (CI, Docker) the system packages are used.
set -euo pipefail
cd "$(dirname "$0")/.."
BUILD=${BUILD_DIR:-build}
EXTRA=()
if [ -d "$HOME/tg-deps/root/usr/include/boost" ]; then
  EXTRA+=(-DCMAKE_INCLUDE_PATH="$HOME/tg-deps/root/usr/include")
fi
if [ -d "$HOME/om-deps/root/usr/bin" ]; then
  R=$HOME/om-deps/root
  L=$R/usr/lib/x86_64-linux-gnu
  export PKG_CONFIG_SYSROOT_DIR=$R
  export PKG_CONFIG_PATH=$L/pkgconfig
  export PATH=$R/usr/bin:$PATH
  export LD_LIBRARY_PATH=$L${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}   # protoc, grpc_cpp_plugin
  # RPATH (not RUNPATH) so the transitive gRPC libs (libupb, absl, ...) resolve from there too
  EXTRA+=(-DCMAKE_BUILD_RPATH="$L" "-DCMAKE_EXE_LINKER_FLAGS=-L$L -Wl,-rpath-link,$L -Wl,--disable-new-dtags")
fi
cmake -S . -B "$BUILD" -DCMAKE_BUILD_TYPE=${BUILD_TYPE:-RelWithDebInfo} "${EXTRA[@]}" ${CMAKE_ARGS:-} >/dev/null
cmake --build "$BUILD" -j"$(nproc)" "$@"
