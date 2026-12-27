#!/bin/sh
# CI entry point. Three tiers, each under its time limit (tools/ci/run.py, CLAUDE.md):
#   inner <component>     under 5 minutes, while developing: one module on linux-gcc
#   outer                 under 20 minutes, before a feature is called done: the
#                         changed components' tests on linux-gcc, format, deps,
#                         compliance, changed tidy
#   last-line             under 60 minutes, before a milestone: linux-gcc's whole tree,
#                         every compiler and preset, ASan, TSan, fuzz, the full tidy
#   status [tier]         what a tier has left at this tree, and its last run's time
#   sample LENGTH [--preset P] [--tests-only|--mutations-only] [--seed N] [--dry-run]
#                         [--unreached] [--under DIR,...]
#                         a budgeted run (5m, 1h; builds included) of the tests and
#                         mutation entries the history says are most worth running:
#                         those not run at their current code, failed and changed since,
#                         flaky, longest unrun (tools/ci/history/history.py; its `stats`)
#   --scope full|m5       explicit scope for tiers/status or build-test (default full)
# Outer and last line run only what changed since it last passed. A run that its budget
# stops fails, and the next run redoes its work. The GitHub workflow runs single stages
# in full:
# Stages:
#   build-test [--keep-going] <preset>...  configure, build, ctest for each preset in
#                         turn; the first failure stops, unless --keep-going. A QEMU
#                         test that timed out runs again alone: passing alone, it is a
#                         "load timeout" line under [ok], not a failure
#   deps [--full]         dependency rules, includes of other components' private
#                         directories, __GXX_MERGED_TYPEINFO_NAMES on every no-OS
#                         compile command, the documents' rows, links, paths and ticks, the
#                         generated indexes, the test cases the compliance matrices and
#                         surveys quote, every mutation spec's `from` texts, rewrap's
#                         sweep of the files changed since main, no
#                         -fno-exceptions or -fno-rtti outside cmake/ (decision 0096)
#                         without a reason, every tool's unit tests (configures
#                         build/linux-gcc when its manifest is older than a CMake file).
#                         When every file changed since origin/main is a document (*.md), a
#                         `[skip]` line names what it leaves out: what reads linux-gcc, and
#                         the unit tests that read no document. --full runs everything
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
# Each stage prints one line, `ci: [ok] <stage> (<seconds> s); log: <path>` or
# `ci: [FAIL] ...` with an excerpt, the unit tests that failed and the path of its log.
# build/ci-logs/<stage>.log is the last run's; a failed run's own log stays in
# build/ci-logs/runs/ when the stage runs again. Set VTR_CI_VERBOSE=1 (implied
# under GitHub Actions) to stream the output instead.
set -eu
cd "$(dirname "$0")/.."
ROOT=$(pwd)

sources() {
  git ls-files '*.cpp' '*.hpp' | grep -E '^(libraries|hal|platforms|tools|examples|tests)/'
}

stage_build_test() {
  preset=$1
  cmake --preset "$preset"
  cmake --build --preset "$preset"
  # Which tests each preset runs (TSan the threaded ones, FMA the numeric ones, long and
  # quiet ones left out) is PRESETS in tools/ci/run.py, the tiers' own list; a
  # selection that matches no test fails.
  python3 tools/ci/run.py ctest "$preset" --scope "${validation_scope:-full}"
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

# The manifest lists the components and their DEPS as of the last configure: a CMake file or
# the registry changed since (an edit, a merge) means configuring again.
refresh_linux_gcc() {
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
}

deps_time() {
  echo "[time] deps: $1 done at $(($(date +%s) - deps_start)) s"
}

# A pass is noted with the state of the files it read, for `check.py gate`
# (tools/ci/deps_passed.py). A failure ends the stage before that: `set -e` holds here.
stage_deps() {
  tree=$(python3 tools/ci/deps_passed.py tree) || tree=
  deps_checks "$@"
  [ -z "$tree" ] || python3 tools/ci/deps_passed.py record "$tree" || true
}

deps_checks() {
  # A change of documents alone leaves out what reads no document, each with its reason
  # (tools/ci/deps_reach.py, whose status 10 no crash gives); --full runs everything.
  # Otherwise the tool tests are those the change can reach (unit_tests.py --affected).
  # A `[time]` line after each part gives the seconds since the stage started.
  whole=1 affected=--affected deps_start=$(date +%s)
  if [ "${1:-}" != --full ]; then
    reach=0
    python3 tools/ci/deps_reach.py || reach=$?
    [ "$reach" -ne 10 ] || whole=0
  else
    affected=
  fi
  # What reads the sources alone comes first, before a configure.
  #
  # The documents (no build tree): component rows, links, anchors and cited paths, ticks
  # over gaps, the generated indexes, and PLAN.md's "What's left" with no phase file left
  # in plan/ without an open item.
  python3 tools/check-deps/docs_check.py &&
    python3 tools/indexes.py check &&
    python3 tools/plan.py check &&
    # The usage guides' index, their code blocks and the root README's (each its example's
    # text), and phase 12l's batch lists (tools/usage/usage.py index and sync write all but
    # the last).
    python3 tools/usage/usage.py check &&
    # Each board's support page is what its manifest, tests and plan items give
    # (tools/boards.py write).
    python3 tools/boards.py check &&
    # Each decision record's Governs line covers the files that cite it (2 s; moved here
    # from `compliance`, which runs after deps in every tier, so a citation outside a
    # Governs line fails in the first stage and in every gate).
    python3 tools/decisions.py check &&
    # The text grid's font header is what its source generates.
    python3 tools/font/gen_font.py --check &&
    # showcases/hello-web.md shows examples/hello-web/hello.cpp and its vtr_app call as they
    # are (its image numbers are `readme_image.py measure --check`'s, which needs a build).
    python3 tools/readme_image.py sources &&
    # Every test case a compliance matrix or survey row quotes exists (a text scan; the
    # rest of the matrices' checks are `ci.sh compliance`'s).
    python3 tools/compliance/compliance.py cases &&
    # Every mutation spec still applies (each entry's `from` once in its file), and no
    # build file or script outside cmake/ turns exceptions or RTTI off without a reason.
    python3 tools/mutate.py --check-spec &&
    # rewrap refills every paragraph of the files changed since main without losing,
    # adding or moving a word (0 to 5 s; a checkout with no main, as CI's, skips it).
    { ! git rev-parse -q --verify main >/dev/null ||
      python3 tools/lint/rewrap.py --selftest-tree --changed; } &&
    python3 tools/check-deps/exception_flags.py &&
    python3 tools/check-deps/check_deps.py --self-test &&
    python3 tools/size/size_check.py --self-test &&
    # The source checks over the whole tree (size, history, API comments, header bodies,
    # names): stale ratchet entries of files nobody linted, and of files gone.
    python3 tools/lint/source_lint.py --all &&
    python3 tools/mutate.py --self-test || return 1
  deps_time 'the documents and sources'
  if [ "$whole" = 0 ]; then
    python3 tools/ci/unit_tests.py --documents
    return
  fi
  refresh_linux_gcc
  deps_time 'the linux-gcc configure'
  # The tool's unit tests (every one with --full), and that those reading documents are
  # the ones above.
  python3 tools/ci/unit_tests.py $affected && deps_time 'the tool tests' &&
    python3 tools/check-deps/check_deps.py build/linux-gcc &&
    # Every linux-gcc test names what `check.py test` builds for it (a build-target:
    # label, build-nothing or its binary), or is held in tools/check-deps/unlabelled-tests.json:
    # naming one that does not builds the whole tree. And those targets make every file of
    # the build tree that its command names. So for each no-OS preset configured here (3 s).
    python3 tools/tests/build_target_labels.py --configured --check &&
    # Every compile command of each configured no-OS tree merges type-info names.
    python3 tools/check-deps/typeinfo_names.py &&
    # check.py list's test names without a configure, against ctest's in every configured
    # tree.
    python3 tools/cmake_tests.py --self-test
}

stage_compliance() {
  # Backticked ctest names in the matrices are looked up in the configured linux-gcc tree.
  [ -f build/linux-gcc/build.ninja ] || cmake --preset linux-gcc >/dev/null
  # (decisions.py check and its unit tests run in `deps`.)
  python3 tools/compliance/compliance.py check
}

stage_standalone() {
  for d in libraries/*/*/ hal/*/ hal/*/*/; do
    [ -f "$d/CMakeLists.txt" ] || continue
    name=$(basename "$d")
    # g++ cannot build these; `check.py gate` builds each alone with Windows' toolchain.
    case $d in hal/windows/*) echo "== standalone: $name: skipped, for Windows only"; continue ;; esac
    b="build/standalone/$name"
    echo "== standalone: $name"
    # A cache another checkout configured (a copy-on-write worktree copies build/, or the
    # library moved): cmake refuses it, so configure afresh.
    if [ -f "$b/CMakeCache.txt" ] && ! grep -qxF "CMAKE_HOME_DIRECTORY:INTERNAL=$(cd "$d" && pwd -P)" "$b/CMakeCache.txt"; then
      rm -f "$b/CMakeCache.txt"
    fi
    # VTR_ASYNC_FRAMES as linux-gcc has it: the tests compare that preset's outputs.
    cmake -S "$d" -B "$b" -G Ninja -DCMAKE_CXX_COMPILER=/usr/bin/g++-14 -DVTR_WERROR=ON \
      -DVTR_ASYNC_FRAMES=ON >/dev/null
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

# VTR_CI_LOGS moves the logs (tools/tests/test_ci_sh.py).
LOGS="${VTR_CI_LOGS:-$ROOT/build/ci-logs}"

# The unit tests a log's unittest reports name as failed, `module.Class.test`, on one line:
# five of them, then how many more (a gate shows a stage's last lines, each cut at 300).
failed_tests() {
  sed -nE 's/^(FAIL|ERROR): .*\(([A-Za-z_][A-Za-z0-9_.]*)\).*/\2/p' "$1" | awk '
    !seen[$0]++ { n++; if (n <= 5) out = out (n > 1 ? "; " : "") $0 }
    END { if (n) print out (n > 5 ? "; and " n - 5 " more" : "") }'
}

# run_stage <label> <function> [args]: runs a stage in a subshell, logged. Each run writes a
# log of its own under runs/, so a run beside it or after it cannot overwrite a failed one;
# <label>.log is a link to it until the stage passes, and then the log itself. The last
# twenty logs left in runs/ (failed, or stopped) are kept for each label.
run_stage() {
  label=$1
  shift
  name=$(echo "$label" | tr ' /' '__')
  latest="$LOGS/$name.log"
  mkdir -p "$LOGS/runs"
  day='[0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9]'
  # shellcheck disable=SC2012,SC2086  # names of our own, and $day is a pattern
  ls -t "$LOGS/runs/$name"-$day-*.log 2>/dev/null | tail -n +20 | while IFS= read -r old; do
    rm -f "$old"
  done
  log="$LOGS/runs/$name-$(date +%Y%m%d-%H%M%S)-$$.log"
  ln -sfn "runs/${log##*/}" "$latest" || true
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
    mv -f "$log" "$latest"
    log=$latest
    echo "ci: [ok] $label (${secs} s); log: $log"
    # A QEMU test that timed out beside the others and passed alone (tools/ci/run.py
    # ctest): not a failure, and not hidden either.
    grep '^run.py ctest: load timeout' "$log" | sed 's/^run.py ctest: /    /' || true
    # What a stage left out, with its reason (deps, for a change of documents alone).
    grep '^\[skip\] deps: ' "$log" | sed 's/^/    /' || true
    return 0
  fi
  echo "ci: [FAIL] $label (${secs} s)"
  # The link again: a run beside this one may have moved it.
  ln -sfn "runs/${log##*/}" "$latest" || true
  grep -E 'error:|undefined (reference|symbol)|check failed|^FAIL(ED|:)|Failed|failed|ERROR:|panic|Timeout|warning:' "$log" |
    sed "s|$ROOT/||g" | awk '!seen[$0]++' | head -20 | sed 's/^/    /'
  echo "    --- tail ---"
  tail -n 8 "$log" | sed "s|$ROOT/||g; s/^/    /"
  tests=$(failed_tests "$log")
  [ -z "$tests" ] || echo "    failed tests: $tests"
  echo "    log: $log"
  exit 1
}

# build_test [--keep-going] <preset>...: each preset in turn. The first failure stops
# (2026-12-14: extra presets were ignored and the run still said [ok]); with --keep-going
# every preset runs, and a last line names the failed ones.
build_test() {
  keep=0
  presets=
  validation_scope=full
  scope_seen=0
  while [ "$#" -gt 0 ]; do
    arg=$1
    shift
    case "$arg" in
      --scope)
        [ "$scope_seen" = 0 ] || { echo 'ci: repeated --scope'; exit 2; }
        scope_seen=1
        [ "$#" -gt 0 ] || { echo 'ci: --scope requires full or m5'; exit 2; }
        validation_scope=$1
        shift
        case "$validation_scope" in full|m5) ;; *) exit 2 ;; esac ;;
      --keep-going) keep=1 ;;
      -*) echo "ci: build-test: unknown option $arg"; exit 2 ;;
      *) presets="$presets $arg" ;;
    esac
  done
  [ -n "$presets" ] || { echo "ci: build-test needs a preset"; exit 2; }
  if [ "$validation_scope" = m5 ]; then LOGS="$LOGS/scope-m5"; fi
  failed=
  count=0
  for preset in $presets; do
    count=$((count + 1))
    if [ "$keep" = 0 ]; then
      run_stage "build-test $preset" stage_build_test "$preset"
      continue
    fi
    # run_stage exits on a failure: a subshell keeps the loop going. set -e is off around
    # it, so the subshell's status is read rather than ending this shell.
    set +e
    (run_stage "build-test $preset" stage_build_test "$preset")
    status=$?
    set -e
    [ "$status" -eq 0 ] || failed="$failed $preset"
  done
  if [ -n "$failed" ]; then
    echo "ci: [FAIL] build-test: $(echo $failed | wc -w) of $count presets failed:$failed"
    exit 1
  fi
}

usage() {
  # The comment block at the top of this file, without its `# `.
  awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print; next } NR > 1 { exit }' "$0"
}

# No arguments prints the usage and fails rather than starting a tier (a bare `ci.sh` once
# began a 20-minute outer run; 12g display self-review).
if [ $# -eq 0 ]; then
  usage >&2
  echo "ci: give a tier or a stage (above)" >&2
  exit 2
fi

# --help after a stage prints the usage too, and an argument a stage does not take is
# refused: ignoring it would run the stage. run.py does the same for the tiers.
case "$1" in
  -h|--help|help) usage; exit 0 ;;
  inner|outer|last-line|status) ;;
  sample) ;;
  *)
    for arg in "$@"; do
      case "$arg" in -h|--help) usage; exit 0 ;; esac
    done
    if [ "$1" != build-test ] && [ $# -gt 1 ] && [ "$*" != 'deps --full' ]; then
      echo "ci: $1 takes no argument: $2 (tools/ci.sh --help)" >&2
      exit 2
    fi ;;
esac

# A stage that builds does not start while a mutation run changes the sources (run.py and
# check.py ask the same).
case "$1" in
  build-test|standalone|packages|tidy|fuzz) python3 tools/mutate/held.py || exit 2 ;;
  sample) python3 "$ROOT/tools/mutate/held.py" || exit 2 ;;
esac

case "$1" in
  build-test)
    shift
    build_test "$@" ;;
  deps) run_stage deps stage_deps "${2:-}" ;;
  compliance) run_stage compliance stage_compliance ;;
  standalone) run_stage standalone stage_standalone ;;
  release) run_stage release stage_release ;;
  packages) run_stage packages stage_packages ;;
  format) run_stage format stage_format ;;
  tidy) run_stage tidy stage_tidy ;;
  fuzz) run_stage fuzz stage_fuzz ;;
  boot-netns) run_stage boot-netns stage_boot_netns ;;
  inner|outer|last-line|status) exec python3 tools/ci/run.py "$@" ;;
  sample) exec python3 tools/ci/history/history.py "$@" ;;
  all) echo "ci: 'all' is gone (2026-12-12): use outer (20 min) or last-line (60 min)"; exit 2 ;;
  *) echo "unknown stage $1"; exit 2 ;;
esac
