#!/bin/sh
# CI entry point. Three tiers, each under its time limit (tools/ci/run.py, CLAUDE.md):
#   inner <component>     under 5 minutes, while developing: one module on linux-gcc
#   outer                 under 20 minutes, before a feature is called done
#   last-line             under 60 minutes, before a milestone: ASan, fuzz, every preset
#   status [tier]         what a tier has left at this tree
# Outer and last line run only what changed since it last passed, and carry work left at
# their deadline over to the next run. The GitHub workflow runs single stages in full:
# Stages:
#   build-test <preset>   configure, build, ctest for one preset
#   deps                  dependency rules, includes of other components' private
#                         directories, the documents' rows, links, paths and ticks, the
#                         generated indexes, every tool's unit tests (configures
#                         build/linux-gcc when its manifest is older than a CMake file)
#   compliance            every compliance-matrix claim cites a test that exists; every
#                         decision record's Governs line and cited items hold
#   standalone           configure+build+test every library on its own
#   release               release-criteria check of every library and platform
#   packages              install every released library and build a consumer of it
#   format                clang-format check on all C++ sources
#   tidy                  clang-tidy on the linux-clang compile database
#   fuzz                  build fuzz targets and run each for a short time
#   boot-netns            one image booted on QEMU + TAP + dnsmasq in a namespace: the
#                         probe that the runner allows it (needs kvm-x86_64 built; the
#                         namespace tests themselves run in build-test, label netns)
#
# Each stage prints one line, `ci: [ok] <stage> (<seconds> s)` or `ci: [FAIL] ...` with an
# excerpt and the path of its full log in build/ci-logs/. Set VTR_CI_VERBOSE=1 (implied
# under GitHub Actions) to stream the output instead.
set -eu
cd "$(dirname "$0")/.."
ROOT=$(pwd)

sources() {
  git ls-files '*.cpp' '*.hpp' | grep -E '^(libraries|hal|platforms|tools|examples|tests)/'
}

NUMERIC_TESTS='^(fmath|linalg|color|wide|stability|timebase|robust|estimation|servo|clocksim|gpsdo)_test$'

stage_build_test() {
  preset=$1
  cmake --preset "$preset"
  cmake --build --preset "$preset"
  case "$preset" in
    linux-tsan) ctest --preset "$preset" -L '^tsan$' ;;
    # x86-64-v3 (FMA): the numeric libraries must give the baseline's results (C-FMA1).
    linux-fma) ctest --preset "$preset" -R "$NUMERIC_TESTS" ;;
    # AArch64 under qemu-aarch64 (user mode): weak memory ordering, the double FMA, 64-bit
    # long double. qemu-user has no io_uring (the tests that run rings are not registered
    # under an emulator, VTR_URING_RUNS in cmake/vtr.cmake) and the namespace tests re-exec
    # host tools, so those are left to x86-64 and to the phase-14 Arm cloud hosts. Scripts
    # run target binaries through the emulator they are given (CMAKE_CROSSCOMPILING_EMULATOR).
    linux-aarch64)
      ctest --preset "$preset" -LE '^(long|netns|example)$' ;;
    # Tests labelled "long" (the simulated week) run optimized only. A label regex matches
    # whole labels: every test also has build-target:<target>, whose name may hold a word.
    linux-clang) ctest --preset "$preset" ;;
    *) ctest --preset "$preset" -LE '^long$' ;;
  esac
}

stage_release() {
  # The manifest comes from linux-gcc. Test names (footprint gates, README names) are read
  # from every preset's CMake files without configuring it (tools/cmake_tests.py).
  [ -f build/linux-gcc/vtr-manifest.json ] || cmake --preset linux-gcc >/dev/null
  python3 tools/release/bump.py --self-test &&
    python3 -m unittest -q tools/tests/test_check_release.py &&
    python3 tools/check-release/check_release.py build/linux-gcc
}

stage_packages() {
  python3 tools/release/package_test.py
}

stage_deps() {
  # The manifest lists the components and their DEPS as of the last configure: a CMake
  # file or the registry changed since (an edit, a merge) means configuring again.
  manifest=build/linux-gcc/vtr-manifest.json
  if [ -f "$manifest" ]; then
    newer=$(git ls-files 'CMakeLists.txt' '*/CMakeLists.txt' '*.cmake' cmake/registry.json \
      CMakePresets.json | while IFS= read -r f; do
        if [ "$f" -nt "$manifest" ]; then echo "$f"; break; fi
      done)
    if [ -n "$newer" ]; then
      echo "ci: deps: $newer is newer than $manifest; configuring linux-gcc again"
      cmake --preset linux-gcc >/dev/null
    fi
  else
    cmake --preset linux-gcc >/dev/null
  fi
  # The documents (no build tree): component rows, links, anchors and cited paths, ticks
  # over gaps, and the generated indexes; then every tool's unit tests.
  python3 tools/check-deps/docs_check.py &&
    python3 tools/indexes.py check &&
    python3 -m unittest discover -q -s tools/tests -p 'test_*.py' &&
    python3 tools/check-deps/check_deps.py --self-test &&
    python3 tools/check-deps/check_deps.py build/linux-gcc &&
    # check.py list's test names without a configure, against ctest's in every configured
    # tree; and the soft size rule's scanner.
    python3 tools/cmake_tests.py --self-test &&
    python3 tools/size/size_check.py --self-test &&
    # The source checks over the whole tree (size, history, API comments, header bodies,
    # names): stale ratchet entries of files nobody linted, and of files gone.
    python3 tools/lint/source_lint.py --all &&
    python3 tools/mutate.py --self-test
}

stage_compliance() {
  # Backticked ctest names in the matrices are looked up in the configured linux-gcc tree.
  [ -f build/linux-gcc/build.ninja ] || cmake --preset linux-gcc >/dev/null
  # (decisions.py's unit tests run with every tool's in `deps`.)
  python3 tools/compliance/compliance.py check &&
    python3 tools/decisions.py check
}

stage_standalone() {
  for d in libraries/*/*/ hal/*/ hal/*/*/; do
    [ -f "$d/CMakeLists.txt" ] || continue
    name=$(basename "$d")
    b="build/standalone/$name"
    echo "== standalone: $name"
    # A cache another checkout configured (a copy-on-write worktree copies build/, or the
    # library moved): cmake refuses it, so configure afresh.
    if [ -f "$b/CMakeCache.txt" ] && ! grep -qxF "CMAKE_HOME_DIRECTORY:INTERNAL=$(cd "$d" && pwd -P)" "$b/CMakeCache.txt"; then
      rm -f "$b/CMakeCache.txt"
    fi
    cmake -S "$d" -B "$b" -G Ninja -DCMAKE_CXX_COMPILER=/usr/bin/g++-14 -DVTR_WERROR=ON >/dev/null
    cmake --build "$b" >/dev/null
    (cd "$b" && ctest --output-on-failure -j8 -LE '^(netns|qemu)$' >/dev/null) || { echo "standalone $name: tests failed"; exit 1; }
  done
}

stage_format() {
  sources | xargs -P8 -n40 clang-format-20 --dry-run --Werror
}

stage_tidy() {
  [ -f build/linux-clang/compile_commands.json ] || cmake --preset linux-clang >/dev/null
  sources | grep -E '\.cpp$' | grep -E '^(libraries|hal)/' |
    grep -v -E '^hal/(aarch64|cortex_m|riscv)/src/' |
    xargs -P8 -n4 clang-tidy-20 -p build/linux-clang --quiet
  # Cortex-M and RV32 sources against their cross GCC's compile database, with its header
  # search list (check.py gcc_cross_tidy_args, decisions 0038 and 0041).
  for x in cortex_m:qemu-cortex-m riscv:qemu-riscv32; do
    dir=${x%%:*} p=${x#*:}
    [ -f "build/$p/compile_commands.json" ] || cmake --preset "$p" >/dev/null
    cmake --build --preset "$p" >/dev/null
    sources | grep -E "^hal/$dir/src/.*\.cpp$" |
      xargs -r clang-tidy-20 -p "build/$p" --quiet \
        $(python3 -c 'import sys; sys.path.insert(0, "tools"); import check; print(" ".join(check.gcc_cross_tidy_args(sys.argv[1])))' "$p")
  done
  # AArch64-only sources against the AArch64 compile database (TIDY_CROSS in check.py).
  [ -f build/qemu-aarch64/compile_commands.json ] || cmake --preset qemu-aarch64 >/dev/null
  cmake --build --preset qemu-aarch64 >/dev/null
  sources | grep -E '^hal/aarch64/src/.*\.cpp$' |
    xargs -n4 clang-tidy-20 -p build/qemu-aarch64 --quiet
}

stage_fuzz() {
  cmake --preset linux-fuzz >/dev/null
  cmake --build --preset linux-fuzz
  # Each target starts from its committed corpus (named in <binary>.corpus), in a scratch
  # copy so CI never writes to the tree. Long campaigns: tools/fuzz/campaign.py.
  find build/linux-fuzz -name '*_fuzz' -type f -perm -u+x | while read -r f; do
    echo "== fuzz: $f"
    work="$f.work"
    rm -rf "$work" && mkdir -p "$work"
    [ -f "$f.corpus" ] && cp -r "$(cat "$f.corpus")"/. "$work"/
    "$f" -max_total_time="${VTR_FUZZ_SECONDS:-20}" -max_len=8192 -print_final_stats=0 \
      -artifact_prefix="$f." "$work" >/dev/null 2>"$f.log" ||
      { tail -40 "$f.log"; exit 1; }
  done
}

stage_boot_netns() {
  python3 tests/integration/netns_probe.py build/kvm-x86_64/vtr/x86_64-uefi/boot_smoke.img
}

LOGS="$ROOT/build/ci-logs"

# run_stage <label> <function> [args]: runs a stage in a subshell, logged.
run_stage() {
  label=$1
  shift
  mkdir -p "$LOGS"
  log="$LOGS/$(echo "$label" | tr ' /' '__').log"
  start=$(date +%s)
  # The inner subshell keeps `set -e` (a stage stops at its first failing command); the
  # outer one records its status, which a pipeline into tee would otherwise hide.
  rm -f "$log.status"
  if [ "${VTR_CI_VERBOSE:-}" = 1 ] || [ "${GITHUB_ACTIONS:-}" = true ]; then
    ( set +e; ( set -e; "$@" ); echo $? >"$log.status" ) 2>&1 | tee "$log"
  else
    ( set +e; ( set -e; "$@" ); echo $? >"$log.status" ) >"$log" 2>&1
  fi
  status=$(cat "$log.status" 2>/dev/null || echo 1)
  rm -f "$log.status"
  secs=$(( $(date +%s) - start ))
  if [ "$status" -eq 0 ]; then
    echo "ci: [ok] $label (${secs} s)"
    return 0
  fi
  echo "ci: [FAIL] $label (${secs} s)"
  grep -E 'error:|undefined (reference|symbol)|check failed|^FAILED|Failed|failed|ERROR:|panic|Timeout|warning:' "$log" |
    sed "s|$ROOT/||g" | awk '!seen[$0]++' | head -20 | sed 's/^/    /'
  echo "    --- tail ---"
  tail -n 8 "$log" | sed "s|$ROOT/||g; s/^/    /"
  echo "    log: build/ci-logs/$(basename "$log")"
  exit 1
}

case "${1:-outer}" in
  build-test) run_stage "build-test $2" stage_build_test "$2" ;;
  deps) run_stage deps stage_deps ;;
  compliance) run_stage compliance stage_compliance ;;
  standalone) run_stage standalone stage_standalone ;;
  release) run_stage release stage_release ;;
  packages) run_stage packages stage_packages ;;
  format) run_stage format stage_format ;;
  tidy) run_stage tidy stage_tidy ;;
  fuzz) run_stage fuzz stage_fuzz ;;
  boot-netns) run_stage boot-netns stage_boot_netns ;;
  inner|outer|last-line|status) exec python3 tools/ci/run.py "$@" ;;
  all) echo "ci: 'all' is gone (2026-12-12): use outer (20 min) or last-line (60 min)"; exit 2 ;;
  *) echo "unknown stage $1"; exit 2 ;;
esac
