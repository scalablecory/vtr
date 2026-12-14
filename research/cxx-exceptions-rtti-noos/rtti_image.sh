#!/bin/bash
# Builds one image of a no-OS preset with RTTI on (every -fno-rtti made -frtti, the
# in-tree runtime linked), in OUT/build-PRESET, for type-info-sizes.md; then the same
# image in the checkout's build/PRESET without it. Compare them with rtti_sizes.py.
# usage, from the checkout root: rtti_image.sh PRESET TARGET OUT
set -e
preset=$1
target=$2
out=$3
here=$(cd "$(dirname "$0")" && pwd)
build=$out/build-$preset
cmake --preset "$preset" -B "$build" -DCMAKE_CXX_COMPILER_LAUNCHER="$here/rtti_cc.sh" \
  -DCMAKE_CXX_LINKER_LAUNCHER="$here/rtti_link.sh" > "$out/$preset-configure.log"
nice cmake --build "$build" -j4 --target vtr_cxxabi vtr_unwind > "$out/$preset-runtime.log"
RTTI_ARCHIVES="$(find "$build" -name libvtr_cxxabi.a) $(find "$build" -name libvtr_unwind.a)"
export RTTI_ARCHIVES
nice cmake --build "$build" -j4 --target "$target" > "$out/$preset-rtti.log"
nice cmake --build "build/$preset" -j4 --target "$target" > "$out/$preset-base.log"
