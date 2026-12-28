# Shared helpers for every vtr library, driver, platform and tool.
#
# A library's CMakeLists.txt:
#   cmake_minimum_required(VERSION 3.28)
#   project(vtr-<name> VERSION 0.1.0 LANGUAGES CXX)
#   include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)
#   vtr_library(NAME <name> KIND portable [HEADER_ONLY] [DEPS ...] [SOURCES ...])
#   vtr_test(NAME <name>_test SOURCES tests/x.cpp DEPS <name>)
#
# Another project uses vtr by including this file and calling vtr_require(<name>), or by
# add_subdirectory of the libraries' own directories (libraries/USAGE.md, "In your own
# program"; tested by tests/consumer/).
get_filename_component(VTR_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

# VTR_IS_GUEST: the project that is built is not one of vtr's, whose directory is in
# VTR_ROOT. A guest builds and installs only what the project asks for.
string(REPLACE "${VTR_ROOT}/" "" _vtr_outside "${CMAKE_SOURCE_DIR}/")
if(_vtr_outside STREQUAL "${CMAKE_SOURCE_DIR}/")
  set(VTR_IS_GUEST TRUE)
  set(_vtr_default OFF)
else()
  set(VTR_IS_GUEST FALSE)
  set(_vtr_default ON)
endif()
option(VTR_BUILD_TESTS "Build tests" ${_vtr_default})
option(VTR_BUILD_BENCHMARKS "Build benchmarks" ${_vtr_default})
option(VTR_BUILD_EXAMPLES "Build examples" ${_vtr_default})
option(VTR_INSTALL "Install the libraries and their CMake packages" ${_vtr_default})
option(VTR_WERROR "Treat warnings as errors" OFF)
option(VTR_FUZZ "Build libFuzzer targets (clang only)" OFF)
# Set by the freestanding toolchain files.
option(VTR_FREESTANDING "Freestanding (native) profile" OFF)
# The full tier of async traces (decision 0107 items 4 and 5, libraries/core/coro's
# async_frame.hpp): every coroutine frame says which one runs and where each awaits. A
# build-wide choice, since its code is inline in every coroutine. On by default for the
# 64-bit no-OS images; off for every hosted build, so a library shipped alone does not pay
# it per await, and the Linux development presets turn it on (CMakePresets.json's
# async-frames); off for the microcontrollers. Any build may set -DVTR_ASYNC_FRAMES=ON or
# OFF. Off, nothing of it is compiled.
if(VTR_FREESTANDING AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|aarch64)$")
  set(_vtr_async_frames ON)
else()
  set(_vtr_async_frames OFF)
endif()
option(VTR_ASYNC_FRAMES "Async frames: the running coroutine and each await's site"
  ${_vtr_async_frames})
# VTR_COMPILE_TESTS: whether the tests are registered in which the compiler only reads a
# source, and refuses it (<name>_refused_<n>). They are given neither the target nor the
# preset's flags, so a sanitizer's or a cross preset would repeat what linux-clang said. A
# test that does pass a flag or the target does not ask this variable.
set(VTR_COMPILE_TESTS ${VTR_BUILD_TESTS})
if(VTR_FREESTANDING OR WIN32 OR CMAKE_CROSSCOMPILING OR
   (CMAKE_CXX_FLAGS AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang"))
  set(VTR_COMPILE_TESTS OFF)
endif()

# How the files of vtr's own directories compile. A project that includes this file keeps
# its settings: these are not set in its directories.
string(REPLACE "${VTR_ROOT}/" "" _vtr_outside "${CMAKE_CURRENT_SOURCE_DIR}/")
if(NOT _vtr_outside STREQUAL "${CMAKE_CURRENT_SOURCE_DIR}/")
  set(CMAKE_CXX_STANDARD 23)
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  set(CMAKE_CXX_EXTENSIONS OFF)
  set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
  # No C++ modules (decision 0005), so no module scanning: CMake's default for C++20 and
  # later adds a scan step and a dyndep file to every object, and gcc's -fmodules-ts flag
  # makes ccache refuse every compile ("unsupported compiler option"), so nothing was cached.
  set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
endif()

# The variables below reach every directory under the one that includes this file first. A
# directory beside it (a project's second add_subdirectory) has none of them yet.
if(NOT DEFINED VTR_REGISTRY)
  # Python runs the generators and the script tests (Python3_EXECUTABLE). Found here once,
  # in the top directory's scope, so every directory below inherits it: no other CMake file
  # calls find_package(Python3), because each call reruns the interpreter checks (about a
  # second each; 126 calls were most of a configure).
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  # For a function that a project calls outside vtr's directories (vtr_trace_names).
  set_property(GLOBAL PROPERTY VTR_PYTHON "${Python3_EXECUTABLE}")

  if(VTR_BUILD_TESTS)
    enable_testing()
  endif()

  # qemu-user, the emulator the linux-aarch64 preset runs its tests under, has no io_uring
  # (io_uring_setup is an unknown syscall there: ENOSYS). A test that sets up a ring is
  # built in every hosted profile but registered only where it can run: vtr_test and
  # vtr_benchmark and vtr_example (RUN) drop those that depend on uring, and a hand-written
  # test checks this variable.
  if(CMAKE_CROSSCOMPILING_EMULATOR OR WIN32)
    set(VTR_URING_RUNS FALSE)
  else()
    set(VTR_URING_RUNS TRUE)
  endif()

  # How much longer a test may take than its plain-build limit: code under an emulator
  # (linux-aarch64 runs qemu-aarch64 on x86-64) runs 10 to 50 times slower, the model
  # checkers and long double references in particular; AddressSanitizer with UBSan two to
  # three times slower, so the long simulations (m1_sim_*, the ECDSA vectors) hit a limit
  # sized for a plain build. vtr_test applies it; a hand-written test multiplies its TIMEOUT.
  if(CMAKE_CROSSCOMPILING_EMULATOR)
    set(VTR_TEST_TIME_SCALE 20)
  elseif(CMAKE_CXX_FLAGS MATCHES "-fsanitize=address")
    set(VTR_TEST_TIME_SCALE 3)
  else()
    set(VTR_TEST_TIME_SCALE 1)
  endif()

  # The registry (cmake/registry.json, review C-G4): areas, hal backends and component lists,
  # read here and by tools/registry.py, so they are kept in one place.
  file(READ "${VTR_ROOT}/cmake/registry.json" VTR_REGISTRY)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${VTR_ROOT}/cmake/registry.json")
  # vtr_registry_list(OUT key...): the JSON array at the key path, as a CMake list.
  function(vtr_registry_list out)
    string(JSON n LENGTH "${VTR_REGISTRY}" ${ARGN})
    set(items "")
    if(n GREATER 0)
      math(EXPR last "${n} - 1")
      foreach(i RANGE ${last})
        string(JSON item GET "${VTR_REGISTRY}" ${ARGN} ${i})
        list(APPEND items "${item}")
      endforeach()
    endif()
    set(${out} "${items}" PARENT_SCOPE)
  endfunction()
  vtr_registry_list(VTR_LIBRARY_AREAS areas)
  vtr_registry_list(VTR_HAL_BACKENDS hal_backends)
  vtr_registry_list(VTR_WINDOWS_COMPONENTS components windows)
endif()

# The targets and functions below are every directory's: made once.
include_guard(GLOBAL)

if(NOT TARGET vtr_warnings)
  add_library(vtr_warnings INTERFACE)
  target_compile_options(vtr_warnings INTERFACE
    -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion
    -Wnon-virtual-dtor -Wimplicit-fallthrough
    $<$<BOOL:${VTR_WERROR}>:-Werror>)
  if(WIN32)
    # Microsoft's headers mark the standard C functions deprecated for its own variants.
    target_compile_definitions(vtr_warnings INTERFACE _CRT_SECURE_NO_WARNINGS)
  endif()
  # Exceptions and RTTI are on, the compilers' default, in every build (decision 0096 item
  # 1): a hosted program uses the toolchain's runtime, and a no-OS image links the in-tree
  # one (libraries/core/unwind and cxxabi, which cmake/vtr-native.cmake's image helpers add).
  add_library(vtr_profile INTERFACE)
  # A no-OS image is one statically linked program, whose linker merges each type's
  # type-info name: <typeinfo> compares type-infos by those addresses (no strcmp, which
  # the platforms' runtimes do not define). libraries/core/cxxabi's matching compares the
  # names themselves.
  if(VTR_FREESTANDING)
    target_compile_definitions(vtr_profile INTERFACE __GXX_MERGED_TYPEINFO_NAMES=1)
    # An image's own <stdexcept>, in front of libstdc++'s, which refuses to compile there.
    # Its bodies are in libraries/core/cxxabi, which wasm does not have.
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|aarch64|riscv32|arm)$")
      target_include_directories(vtr_profile SYSTEM INTERFACE
        ${VTR_ROOT}/libraries/core/cxxabi/freestanding)
    endif()
  endif()
  # Pay-for-use at link time: each function and object in its own section, and programs
  # linked with section GC, so code no composition reaches (a protocol a stack's limits
  # leave out, net::stack::protocol_hooks) is not in the binary.
  target_compile_options(vtr_profile INTERFACE -ffunction-sections -fdata-sections)
  # Evaluate on the final consumer: direct options precede interface options.
  if(WIN32)
    # /DEBUG turns the collection off unless it is asked for. No folding of identical
    # functions: two functions must keep two addresses (a vtable-like table compares them).
    target_link_options(vtr_profile INTERFACE LINKER:/OPT:REF LINKER:/OPT:NOICF)
  else()
    target_link_options(vtr_profile INTERFACE
      "$<IF:$<BOOL:$<TARGET_PROPERTY:VTR_NO_GC_SECTIONS>>,LINKER:--no-gc-sections,LINKER:--gc-sections>")
  endif()
  # Floating point is evaluated as written: no fused multiply-add the source does not ask
  # for. GCC contracts across statements by default in C++ and clang within expressions,
  # so wherever FMA exists (x86-64-v3, every AArch64) fmath's error-free transforms and
  # accuracy claims change and constant evaluation (never contracted) disagrees with run
  # time (review 2026-12-09, C-FMA1: three answers from one source, pow at 2 ulp).
  target_compile_options(vtr_profile INTERFACE -ffp-contract=off)
  # Every target of the build, so no two of its files see a coroutine frame differently.
  if(VTR_ASYNC_FRAMES)
    target_compile_definitions(vtr_profile INTERFACE VTR_ASYNC_FRAMES=1)
  endif()
endif()

# A name in DEPS that stands for the component of the system that is built for: random-system
# is random-linux or random-windows, which have <vtr/random/system.hpp> each, and x509-system
# is x509-linux or x509-windows, with <vtr/x509/system_anchors.hpp> (decision 0242 items 8
# and 15), net-system is net-linux or net-windows, with <vtr/net/system_network.hpp>
# (decision 0261), log-system is log-linux or log-windows, with <vtr/log/system.hpp>, and
# secrets-system is secrets-linux or secrets-windows, with <vtr/secrets/system.hpp>
# (decision 0279). vtr::random-system is the target. A build without a system has none.
set(VTR_SYSTEM_COMPONENTS random x509 net log secrets)
function(_vtr_component name out)
  set(${out} "${name}" PARENT_SCOPE)
  foreach(c IN LISTS VTR_SYSTEM_COMPONENTS)
    if("${name}" STREQUAL "${c}-system" AND NOT VTR_FREESTANDING)
      if(WIN32)
        set(${out} "${c}-windows" PARENT_SCOPE)
      else()
        set(${out} "${c}-linux" PARENT_SCOPE)
      endif()
    endif()
  endforeach()
endfunction()

# Directories searched for a dependency named NAME. Libraries sit in sub-areas
# (decision 0024); hardware- and OS-specific components in hal/ (decision 0025), as
# hal/<name> or hal/<backend>/<name>.
function(_vtr_find_dir name out)
  _vtr_component(${name} name)
  set(bases)
  foreach(area IN LISTS VTR_LIBRARY_AREAS)
    list(APPEND bases libraries/${area})
  endforeach()
  foreach(backend IN LISTS VTR_HAL_BACKENDS)
    list(APPEND bases hal/${backend})
  endforeach()
  foreach(base ${bases} hal platforms tools)
    if(EXISTS "${VTR_ROOT}/${base}/${name}/CMakeLists.txt")
      set(${out} "${VTR_ROOT}/${base}/${name}" PARENT_SCOPE)
      return()
    endif()
  endforeach()
  message(FATAL_ERROR "vtr: unknown component '${name}'")
endfunction()

function(vtr_target_name name out)
  _vtr_component(${name} name)
  string(REPLACE "-" "_" t "${name}")
  set(${out} "vtr_${t}" PARENT_SCOPE)
endfunction()

# Make sure component NAME exists as a target, adding it from its directory if needed.
# A component whose vtr_library call is still requiring its own dependencies is not
# added again: a dependency's tests may need it (x509's tests use x509-crypto, which
# depends on x509), and its target exists by the time the build is generated.
# One that defines no target for this processor (hal/x86_64 on an Arm host) is added once.
# On Windows a component the registry does not list (components.windows) comes as a library
# alone, without its tests, benchmarks and examples: nothing is claimed of it there. The
# helpers in tools/ are in no list and keep theirs.
function(vtr_require name)
  _vtr_component(${name} name)
  vtr_target_name(${name} t)
  get_property(defining GLOBAL PROPERTY VTR_DEFINING_${t})
  get_property(added GLOBAL PROPERTY VTR_ADDED_${t})
  if(NOT TARGET ${t} AND NOT defining AND NOT added)
    set_property(GLOBAL PROPERTY VTR_ADDED_${t} TRUE)
    _vtr_find_dir(${name} dir)
    if(WIN32)
      foreach(kind TESTS BENCHMARKS EXAMPLES)
        # The cache's value, whatever the component that asks for this one was given.
        set(VTR_BUILD_${kind} "$CACHE{VTR_BUILD_${kind}}")
        if(NOT name IN_LIST VTR_WINDOWS_COMPONENTS AND NOT dir STREQUAL "${VTR_ROOT}/tools/${name}")
          set(VTR_BUILD_${kind} OFF)
        endif()
      endforeach()
    endif()
    add_subdirectory("${dir}" "${CMAKE_BINARY_DIR}/vtr/${name}")
  endif()
endfunction()

# _vtr_unavailable(OUT component...): the first of the components that the target's operating
# system cannot build (on Windows, a hal/linux one), or empty. A test, benchmark or example
# that needs one is not made: a portable library's io_uring example, for instance.
function(_vtr_unavailable out)
  set(${out} "" PARENT_SCOPE)
  if(NOT WIN32)
    return()
  endif()
  foreach(name IN LISTS ARGN)
    _vtr_find_dir(${name} dir)
    if(dir MATCHES "/hal/linux/")
      set(${out} ${name} PARENT_SCOPE)
      return()
    endif()
  endforeach()
endfunction()

# What every consumer of a vtr header on Windows compiles with (decision 0210 item 3): the
# Microsoft ABI ignores [[no_unique_address]] and spells the attribute that works
# [[msvc::no_unique_address]]. The library's headers refuse a macro of that name unless
# told that it is meant.
function(_vtr_windows_interface target scope)
  if(WIN32)
    target_compile_definitions(${target} ${scope}
      _ALLOW_KEYWORD_MACROS no_unique_address=msvc::no_unique_address)
  endif()
endfunction()

# Record in the manifest read by tools/check-deps.
function(_vtr_manifest name kind dir deps)
  string(REPLACE ";" "\",\"" d "${deps}")
  if(d)
    set(d "\"${d}\"")
  endif()
  set_property(GLOBAL APPEND PROPERTY VTR_MANIFEST_ENTRIES
    "{\"name\":\"${name}\",\"kind\":\"${kind}\",\"dir\":\"${dir}\",\"deps\":[${d}]}")
endfunction()

# Whether one of the components' targets (ARGN), whose vtr_library has returned, stands on
# `component`, iocp or x509-windows, however far below.
function(_vtr_over component out)
  set(${out} FALSE PARENT_SCOPE)
  foreach(dt IN LISTS ARGN)
    get_property(over GLOBAL PROPERTY VTR_OVER_${component}_${dt})
    if(over)
      set(${out} TRUE PARENT_SCOPE)
    endif()
  endforeach()
endfunction()

function(vtr_library)
  cmake_parse_arguments(A "HEADER_ONLY" "NAME;KIND" "DEPS;SOURCES" ${ARGN})
  if(NOT A_KIND MATCHES "^(portable|hosted|driver|machine|platform|tool)$")
    message(FATAL_ERROR "vtr_library(${A_NAME}): bad KIND '${A_KIND}'")
  endif()
  vtr_target_name(${A_NAME} t)
  if(TARGET ${t})
    return()
  endif()
  set_property(GLOBAL PROPERTY VTR_DEFINING_${t} TRUE)
  foreach(d IN LISTS A_DEPS)
    vtr_require(${d})
  endforeach()
  set(dep_targets "")
  foreach(d IN LISTS A_DEPS)
    vtr_target_name(${d} dt)
    list(APPEND dep_targets ${dt})
  endforeach()

  if(A_HEADER_ONLY)
    add_library(${t} INTERFACE)
    target_include_directories(${t} INTERFACE
      $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)
    target_link_libraries(${t} INTERFACE ${dep_targets})
    target_compile_features(${t} INTERFACE cxx_std_23)
    _vtr_windows_interface(${t} INTERFACE)
  else()
    add_library(${t} STATIC ${A_SOURCES})
    target_include_directories(${t} PUBLIC
      $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)
    target_link_libraries(${t} PUBLIC ${dep_targets} PRIVATE $<BUILD_INTERFACE:vtr_warnings> $<BUILD_INTERFACE:vtr_profile>)
    target_compile_features(${t} PUBLIC cxx_std_23)
    _vtr_windows_interface(${t} PUBLIC)
  endif()
  add_library(vtr::${A_NAME} ALIAS ${t})
  foreach(system_component IN LISTS VTR_SYSTEM_COMPONENTS)
    _vtr_component(${system_component}-system named)
    if(named STREQUAL A_NAME)
      add_library(vtr::${system_component}-system ALIAS ${t})
    endif()
  endforeach()
  foreach(component iocp x509-windows)
    _vtr_over(${component} over ${dep_targets})
    if(over OR A_NAME STREQUAL component)
      set_property(GLOBAL PROPERTY VTR_OVER_${component}_${t} TRUE)
    endif()
  endforeach()
  set_target_properties(${t} PROPERTIES VTR_KIND ${A_KIND} EXPORT_NAME ${A_NAME})
  _vtr_manifest(${A_NAME} ${A_KIND} "${CMAKE_CURRENT_SOURCE_DIR}" "${A_DEPS}")
  _vtr_link_system_pages(${A_NAME} ${t})

  if(VTR_INSTALL AND NOT A_KIND STREQUAL "tool")
    include(GNUInstallDirs)
    install(TARGETS ${t} EXPORT vtr-${A_NAME}-targets)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/include")
      install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/" DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
    endif()
    install(EXPORT vtr-${A_NAME}-targets NAMESPACE vtr::
      DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/vtr-${A_NAME})
    set(cfg "${CMAKE_BINARY_DIR}/vtr-pkg/vtr-${A_NAME}-config.cmake")
    set(body "include(CMakeFindDependencyMacro)\n")
    foreach(d IN LISTS A_DEPS)
      string(APPEND body "find_dependency(vtr-${d})\n")
    endforeach()
    string(APPEND body "include(\"\${CMAKE_CURRENT_LIST_DIR}/vtr-${A_NAME}-targets.cmake\")\n")
    file(WRITE "${cfg}" "${body}")
    # find_package(vtr-<name> <version>): while 0.x, a minor version is a breaking one
    # (decision 0003), so only the same minor is compatible.
    include(CMakePackageConfigHelpers)
    set(ver "${CMAKE_BINARY_DIR}/vtr-pkg/vtr-${A_NAME}-config-version.cmake")
    write_basic_package_version_file("${ver}" VERSION ${PROJECT_VERSION}
      COMPATIBILITY SameMinorVersion)
    install(FILES "${cfg}" "${ver}" DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/vtr-${A_NAME})
  endif()
endfunction()

# The system's page source in a hosted build (decision 0113 item 5): the library
# <vtr/allocators/pages.hpp> belongs to links the archive vtr::system-pages, from the
# operating system's backend. registry.json's system_pages names all three. The linker
# takes the archive's one member only for a function that nothing before it defines, so a
# program that takes no pages has none of it, and a program's own source replaces it. A
# program whose own source is in a library sets the property VTR_OWN_SYSTEM_PAGES, which
# leaves the archive out whatever the link order. A no-OS build has its platform's.
function(_vtr_link_system_pages name target)
  string(JSON library GET "${VTR_REGISTRY}" system_pages library)
  if(VTR_FREESTANDING OR NOT name STREQUAL library)
    return()
  endif()
  if(WIN32)
    string(JSON backend GET "${VTR_REGISTRY}" system_pages windows)
  else()
    string(JSON backend GET "${VTR_REGISTRY}" system_pages linux)
  endif()
  target_link_libraries(${target} INTERFACE
    "$<$<NOT:$<BOOL:$<TARGET_PROPERTY:VTR_OWN_SYSTEM_PAGES>>>:$<TARGET_NAME:vtr_system_pages>>")
  vtr_require(${backend})
endfunction()

# vtr_system_pages(SOURCES ... [LIBS ...]): a backend's page source, as vtr::system-pages.
# It is installed in the package of the library that links it: a package of the backend's
# would need that one, and be needed by it.
function(vtr_system_pages)
  cmake_parse_arguments(A "" "" "SOURCES;LIBS" ${ARGN})
  string(JSON library GET "${VTR_REGISTRY}" system_pages library)
  vtr_target_name(${library} t)
  add_library(vtr_system_pages STATIC ${A_SOURCES})
  add_library(vtr::system-pages ALIAS vtr_system_pages)
  set_target_properties(vtr_system_pages PROPERTIES EXPORT_NAME system-pages)
  target_compile_features(vtr_system_pages PRIVATE cxx_std_23)
  # The headers alone: a link to the library would be a cycle.
  target_include_directories(vtr_system_pages
    PRIVATE "$<TARGET_PROPERTY:${t},INTERFACE_INCLUDE_DIRECTORIES>")
  _vtr_windows_interface(vtr_system_pages PRIVATE)
  target_link_libraries(vtr_system_pages PUBLIC ${A_LIBS}
    PRIVATE $<BUILD_INTERFACE:vtr_warnings> $<BUILD_INTERFACE:vtr_profile>)
  if(VTR_INSTALL)
    install(TARGETS vtr_system_pages EXPORT vtr-${library}-targets)
  endif()
endfunction()

function(_vtr_link_common target)
  target_link_libraries(${target} PRIVATE vtr_warnings vtr_profile)
endfunction()

# _vtr_runs_here(OUT component...): whether a program with these DEPS can run where it is
# built: not one that sets up a ring (it names uring, or net-system, which is over it on
# Linux) where there is no io_uring.
function(_vtr_runs_here out)
  set(${out} TRUE PARENT_SCOPE)
  if(NOT VTR_URING_RUNS AND ("uring" IN_LIST ARGN OR ("net-system" IN_LIST ARGN AND NOT WIN32)))
    set(${out} FALSE PARENT_SCOPE)
  endif()
endfunction()

# What stands on iocp (by its DEPS, ARGN) and is run by a test is linked with iocp's guard,
# which ends it before it lets another computer in, and before the firewall asks the person at
# the screen. `asks_names`: it asks name servers, from a UDP socket on any address of this
# computer at a port of Windows' choice, which the guard refuses to the others. In the same way
# what stands on x509-windows is linked with a guard that ends it before it asks Windows' own
# engine for a certificate chain, which may add an authority to this computer's list.
# _vtr_guard_networks decides it when everything is defined: a component's tests may depend on
# one that depends on the component, and is only half defined when they are registered. The
# test windows_programs_guarded reads the finished build.
function(_vtr_guard_network target asks_names)
  if(NOT WIN32)
    return()
  endif()
  set(dep_targets "")
  foreach(d IN LISTS ARGN)
    vtr_target_name(${d} dt)
    list(APPEND dep_targets ${dt})
  endforeach()
  set_target_properties(${target} PROPERTIES
    VTR_GUARD_DEPS "${dep_targets}" VTR_GUARD_ASKS_NAMES "${asks_names}")
  set_property(GLOBAL APPEND PROPERTY VTR_GUARD_PROGRAMS ${target})
endfunction()

# At the end of the top-level configure; `root` is VTR_ROOT, which a guest's directory has not.
function(_vtr_guard_networks root)
  get_property(programs GLOBAL PROPERTY VTR_GUARD_PROGRAMS)
  set_property(GLOBAL PROPERTY VTR_GUARD_PROGRAMS "") # each include of this file asks for a call
  foreach(target IN LISTS programs)
    get_target_property(dep_targets ${target} VTR_GUARD_DEPS)
    _vtr_over(x509-windows over ${dep_targets})
    if(over)
      target_sources(${target} PRIVATE
        ${root}/hal/windows/x509-windows/tests/x509_windows_own_engine.cpp)
    endif()
    _vtr_over(iocp over ${dep_targets})
    if(over)
      target_sources(${target} PRIVATE ${root}/hal/windows/iocp/tests/iocp_loopback_only.cpp)
      get_target_property(asks_names ${target} VTR_GUARD_ASKS_NAMES)
      if(asks_names)
        target_compile_definitions(${target} PRIVATE VTR_TEST_ASKS_NAMES)
      endif()
    endif()
  endforeach()
endfunction()

# Appends the label build-target:TARGET to TEST: `check.py test` builds that target alone.
# ctest gives no command for a test whose executable does not exist yet, so in a fresh tree
# the label is the only way to know what to build. A selection by label matches it whole
# (`-LE '^(long|quiet)$'`), since the target's name may contain another label's word.
function(_vtr_build_target test target)
  set_property(TEST ${test} APPEND PROPERTY LABELS "build-target:${target}")
endfunction()

# Builds TEST so that vtr/allocators/testing/refuse_nth.hpp can refuse a request to the
# default pool. The macro changes inline functions, which must be the same in the whole
# program, so the sources of the static libraries linked (LIBRARIES and what they link) are
# compiled into the test with it; the linker then takes nothing from the archives. The
# system's page source keeps its archive: it does not include the pool.
function(_vtr_refuses_nth test)
  target_compile_definitions(${test} PRIVATE VTR_ALLOC_TEST_REFUSES)
  _vtr_compile_in(${test} ${ARGN})
endfunction()
# The sources of LIBRARIES and of what they link, each library's once: the property
# VTR_COMPILED_IN of TEST lists those done.
function(_vtr_compile_in test)
  foreach(t IN LISTS ARGN)
    get_property(done TARGET ${test} PROPERTY VTR_COMPILED_IN)
    if(TARGET ${t} AND NOT t IN_LIST done)
      set_property(TARGET ${test} APPEND PROPERTY VTR_COMPILED_IN ${t})
      get_property(type TARGET ${t} PROPERTY TYPE)
      if(type STREQUAL "STATIC_LIBRARY")
        get_property(dir TARGET ${t} PROPERTY SOURCE_DIR)
        get_property(sources TARGET ${t} PROPERTY SOURCES)
        list(TRANSFORM sources PREPEND "${dir}/" REGEX "^[^/$]")
        target_sources(${test} PRIVATE ${sources})
      endif()
      get_property(links TARGET ${t} PROPERTY INTERFACE_LINK_LIBRARIES)
      _vtr_compile_in(${test} ${links})
    endif()
  endforeach()
endfunction()

# Hosted test executable registered with ctest. Skipped in freestanding builds. ARGS are
# passed to the test (a test-case filter, for instance). REFUSES_NTH: _vtr_refuses_nth.
function(vtr_test)
  cmake_parse_arguments(A "REFUSES_NTH;ASKS_NAMES" "NAME;TIMEOUT;SHARDS"
    "SOURCES;DEPS;LABELS;ARGS" ${ARGN})
  _vtr_unavailable(unavailable ${A_DEPS})
  if(WIN32 AND NOT unavailable)
    # A test program that does not compile there (the registry gives the reason).
    string(JSON unavailable ERROR_VARIABLE ported
      GET "${VTR_REGISTRY}" windows_unported_tests ${A_NAME})
    if(ported)
      set(unavailable "")
    endif()
  endif()
  if(VTR_FREESTANDING OR NOT VTR_BUILD_TESTS OR unavailable)
    return()
  endif()
  vtr_require(testing)
  set(deps "")
  foreach(d IN LISTS A_DEPS)
    vtr_require(${d})
    vtr_target_name(${d} dt)
    list(APPEND deps ${dt})
  endforeach()
  add_executable(${A_NAME} ${A_SOURCES})
  target_link_libraries(${A_NAME} PRIVATE ${deps} vtr_testing vtr_testing_main)
  _vtr_link_common(${A_NAME})
  if(A_REFUSES_NTH)
    _vtr_refuses_nth(${A_NAME} ${deps} vtr_testing vtr_testing_main)
  endif()
  _vtr_guard_network(${A_NAME} "${A_ASKS_NAMES}" ${A_DEPS})
  _vtr_runs_here(runs ${A_DEPS})
  if(NOT runs)
    return()
  endif()
  # SHARDS N: a binary too slow for one test (over a minute) runs as N ctest tests,
  # NAME_1 to NAME_N, each with every N-th case (the harness's --shard=K/N); together they
  # run every case once. TIMEOUT is each shard's.
  set(tests ${A_NAME})
  if(A_SHARDS GREATER 1)
    set(tests "")
    foreach(k RANGE 1 ${A_SHARDS})
      add_test(NAME ${A_NAME}_${k} COMMAND ${A_NAME} --shard=${k}/${A_SHARDS} ${A_ARGS})
      list(APPEND tests ${A_NAME}_${k})
    endforeach()
  else()
    add_test(NAME ${A_NAME} COMMAND ${A_NAME} ${A_ARGS})
  endif()
  if(NOT A_TIMEOUT)
    set(A_TIMEOUT 120)
  endif()
  math(EXPR A_TIMEOUT "${A_TIMEOUT} * ${VTR_TEST_TIME_SCALE}")
  foreach(t IN LISTS tests)
    # The harness exits 77 when every case it ran called SKIP: ctest reports a skip, not a
    # pass.
    set_tests_properties(${t} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT ${A_TIMEOUT})
    if(A_LABELS)
      set_tests_properties(${t} PROPERTIES LABELS "${A_LABELS}")
    endif()
    _vtr_build_target(${t} ${A_NAME})
  endforeach()
endfunction()

# Hosted benchmark executable (not run by ctest except as a smoke run with --quick). COUNTS is the
# file of its limits on counted instructions, which hold on linux-clang (tools/perf/counts.py).
function(vtr_benchmark)
  cmake_parse_arguments(A "ASKS_NAMES" "NAME;COUNTS" "SOURCES;DEPS" ${ARGN})
  _vtr_unavailable(unavailable ${A_DEPS})
  if(VTR_FREESTANDING OR NOT VTR_BUILD_BENCHMARKS OR unavailable)
    return()
  endif()
  vtr_require(bench)
  set(deps "")
  foreach(d IN LISTS A_DEPS)
    vtr_require(${d})
    vtr_target_name(${d} dt)
    list(APPEND deps ${dt})
  endforeach()
  add_executable(${A_NAME} ${A_SOURCES})
  target_link_libraries(${A_NAME} PRIVATE ${deps} vtr_bench)
  _vtr_link_common(${A_NAME})
  _vtr_guard_network(${A_NAME} "${A_ASKS_NAMES}" ${A_DEPS})
  _vtr_runs_here(runs ${A_DEPS})
  if(VTR_BUILD_TESTS AND runs)
    add_test(NAME ${A_NAME}_smoke COMMAND ${A_NAME} --quick)
    set_tests_properties(${A_NAME}_smoke PROPERTIES LABELS bench-smoke TIMEOUT 120)
    _vtr_build_target(${A_NAME}_smoke ${A_NAME})
    if(A_COUNTS AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING AND
       CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64" AND NOT CMAKE_CXX_FLAGS AND
       CMAKE_CXX_COMPILER STREQUAL "/usr/bin/clang++-20" AND
       CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
      add_test(NAME ${A_NAME}_counts COMMAND ${Python3_EXECUTABLE}
        ${VTR_ROOT}/tools/perf/counts.py check ${CMAKE_CURRENT_SOURCE_DIR}/${A_COUNTS}
        $<TARGET_FILE:${A_NAME}>)
      set_tests_properties(${A_NAME}_counts PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
      _vtr_build_target(${A_NAME}_counts ${A_NAME})
    endif()
  endif()
endfunction()

# The programs whose sizes a README's table compares: SOURCE built once for each of PARTS, as
# <NAME>_<part> with PART defined. On linux-clang on an x86-64, where the table holds, the test
# <NAME>_table compares them with it (tools/footprint/size_table.py); elsewhere nothing builds them.
function(vtr_size_programs)
  cmake_parse_arguments(A "" "NAME;SOURCE" "PARTS;DEPS" ${ARGN})
  _vtr_unavailable(unavailable ${A_DEPS})
  if(VTR_FREESTANDING OR NOT VTR_BUILD_TESTS OR unavailable)
    return()
  endif()
  set(compared FALSE)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING AND
     CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64" AND NOT CMAKE_CXX_FLAGS AND
     CMAKE_CXX_COMPILER STREQUAL "/usr/bin/clang++-20" AND
     CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
    set(compared TRUE)
  endif()
  set(deps "")
  foreach(d IN LISTS A_DEPS)
    vtr_require(${d})
    vtr_target_name(${d} dt)
    list(APPEND deps ${dt})
  endforeach()
  set(programs "")
  foreach(part IN LISTS A_PARTS)
    add_executable(${A_NAME}_${part} ${A_SOURCE})
    target_compile_definitions(${A_NAME}_${part} PRIVATE PART=${part})
    target_link_libraries(${A_NAME}_${part} PRIVATE ${deps})
    _vtr_link_common(${A_NAME}_${part})
    if(NOT compared)
      set_target_properties(${A_NAME}_${part} PROPERTIES EXCLUDE_FROM_ALL TRUE)
    endif()
    list(APPEND programs $<TARGET_FILE:${A_NAME}_${part}>)
  endforeach()
  if(compared)
    get_filename_component(component ${CMAKE_CURRENT_SOURCE_DIR} NAME)
    add_test(NAME ${A_NAME}_table COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/size_table.py ${component} --built ${programs})
    set_tests_properties(${A_NAME}_table PROPERTIES TIMEOUT 60)
    foreach(part IN LISTS A_PARTS)
      _vtr_build_target(${A_NAME}_table ${A_NAME}_${part})
    endforeach()
  endif()
endfunction()

# Hosted example executable.
# A standalone example. RUN: also a test (exit status 0, with ARGS). OUTPUT <file>: that
# test also compares what the program prints with the file (tools/usage/run_example.py);
# DRIVER <script.py>: the script starts the program, whose command is its arguments, and
# what the script prints is compared (a server and its client). STATUS <n>: the exit status
# that OUTPUT's test expects, for a program that refuses its input. BOARD <processor>: a
# board's code, compiled but never linked or run, on hosts and in the no-OS presets of that
# CMAKE_SYSTEM_PROCESSOR (the test <name>_compiles makes a preset build it); it takes no
# other option than SOURCES and DEPS. FOOTPRINT <component>:
# registers <component>_footprint, the library's footprint gate (decision 0010, M1b item
# 1): the example is its minimal consumer and must link nothing from libraries outside
# the component's dependency closure (and the DEPS listed after it, used on purpose).
function(vtr_example)
  cmake_parse_arguments(A "RUN;ASKS_NAMES" "NAME;FOOTPRINT;OUTPUT;DRIVER;STATUS;BOARD"
    "SOURCES;DEPS;ARGS" ${ARGN})
  if((A_DRIVER OR DEFINED A_STATUS) AND NOT A_OUTPUT)
    message(FATAL_ERROR
      "vtr_example(${A_NAME}): a DRIVER or a STATUS needs an OUTPUT to compare with")
  endif()
  if(A_BOARD AND (A_RUN OR A_OUTPUT OR A_FOOTPRINT))
    message(FATAL_ERROR "vtr_example(${A_NAME}): a BOARD's code does not run here")
  endif()
  _vtr_unavailable(unavailable ${A_DEPS})
  if(NOT VTR_BUILD_EXAMPLES OR unavailable)
    return()
  endif()
  if(A_BOARD)
    if(VTR_FREESTANDING AND NOT CMAKE_SYSTEM_PROCESSOR STREQUAL A_BOARD)
      return()
    endif()
    set(deps "")
    foreach(d IN LISTS A_DEPS)
      vtr_require(${d})
      vtr_target_name(${d} dt)
      get_property(defining GLOBAL PROPERTY VTR_DEFINING_${dt})
      if(NOT TARGET ${dt} AND NOT defining)
        return() # the processor of this host has no such component
      endif()
      list(APPEND deps ${dt})
    endforeach()
    add_library(${A_NAME} OBJECT ${A_SOURCES})
    target_link_libraries(${A_NAME} PRIVATE ${deps})
    target_link_libraries(${A_NAME} PRIVATE vtr_warnings vtr_profile)
    # tools/usage/usage_guide.py counts these files as held by a build.
    foreach(s IN LISTS A_SOURCES)
      set_property(GLOBAL APPEND PROPERTY VTR_BOARD_EXAMPLES ${CMAKE_CURRENT_SOURCE_DIR}/${s})
    endforeach()
    # The gate and most presets build only what a test names; this one fails when the
    # object files are not there.
    if(VTR_BUILD_TESTS)
      add_test(NAME ${A_NAME}_compiles
        COMMAND ${CMAKE_COMMAND} -E md5sum $<TARGET_OBJECTS:${A_NAME}> COMMAND_EXPAND_LISTS)
      set_tests_properties(${A_NAME}_compiles PROPERTIES LABELS example TIMEOUT 60)
      _vtr_build_target(${A_NAME}_compiles ${A_NAME})
    endif()
    return()
  endif()
  if(VTR_FREESTANDING)
    return()
  endif()
  if(VTR_NO_STD_PRINT) # set by a toolchain file whose standard library is older
    foreach(s IN LISTS A_SOURCES)
      get_filename_component(path ${s} ABSOLUTE)
      file(STRINGS ${path} prints REGEX "^#include <print>")
      if(prints)
        return()
      endif()
    endforeach()
  endif()
  set(deps "")
  foreach(d IN LISTS A_DEPS)
    vtr_require(${d})
    vtr_target_name(${d} dt)
    list(APPEND deps ${dt})
  endforeach()
  add_executable(${A_NAME} ${A_SOURCES})
  target_link_libraries(${A_NAME} PRIVATE ${deps})
  _vtr_link_common(${A_NAME})
  if(NOT VTR_BUILD_TESTS)
    return()
  endif()
  _vtr_runs_here(runs ${A_DEPS})
  _vtr_guard_network(${A_NAME} "${A_ASKS_NAMES}" ${A_DEPS})
  if((A_RUN OR A_OUTPUT) AND runs)
    set(command ${A_NAME})
    if(A_OUTPUT)
      set(driver "")
      set(program ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:${A_NAME}>)
      if(A_DRIVER)
        set(driver ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/${A_DRIVER})
        if(CMAKE_CROSSCOMPILING_EMULATOR)
          # One word that runs the program, so that no driver has to tell where the
          # emulator's words end and its own arguments begin.
          set(program ${CMAKE_CURRENT_BINARY_DIR}/emulated/${A_NAME})
          list(JOIN CMAKE_CROSSCOMPILING_EMULATOR "' '" emulator)
          file(GENERATE OUTPUT ${program}
            CONTENT "#!/bin/sh\nexec '${emulator}' '$<TARGET_FILE:${A_NAME}>' \"$@\"\n"
            FILE_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
        endif()
      endif()
      set(status "")
      if(DEFINED A_STATUS)
        set(status --status ${A_STATUS})
      endif()
      # ctest puts the emulator only before a command that is itself a target.
      set(command ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/usage/run_example.py ${status}
        ${CMAKE_CURRENT_SOURCE_DIR}/${A_OUTPUT} -- ${driver} ${program})
    endif()
    add_test(NAME ${A_NAME}_runs COMMAND ${command} ${A_ARGS})
    set_tests_properties(${A_NAME}_runs PROPERTIES LABELS example TIMEOUT 60)
    _vtr_build_target(${A_NAME}_runs ${A_NAME})
  endif()
  if(A_FOOTPRINT AND NOT WIN32) # a Windows program has no symbol table: nothing to check
    set(also "")
    foreach(d IN LISTS A_DEPS)
      _vtr_component(${d} d) # the manifest has net-linux, not net-system
      list(APPEND also --also ${d})
    endforeach()
    add_test(NAME ${A_FOOTPRINT}_footprint COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py consumer $<TARGET_FILE:${A_NAME}>
      --component ${A_FOOTPRINT} --manifest ${CMAKE_BINARY_DIR}/vtr-manifest.json ${also})
    set_tests_properties(${A_FOOTPRINT}_footprint PROPERTIES LABELS footprint TIMEOUT 60)
    _vtr_build_target(${A_FOOTPRINT}_footprint ${A_NAME})
  endif()
endfunction()

# vtr_trace_names(TARGET t APP_SOURCES ...)
# A hosted executable's function-name table (decision 0107 item 10): after each link of
# `t`, tools/image-builder/trace_names.py --append writes the table at the end of its file,
# its functions classed as the application's when declared in one of APP_SOURCES (the
# debug information's declaring file), and throw-trace-linux's appended_names reads it back
# (web_host::hosted_symbols does). vtr_app's TRACES gives it to the Linux process; a test
# that reads its own names (a twin showing the error page) calls this on its executable.
# The classes come from the debug information, so the target's own sources compile with
# -g whatever the build type; a library that compiles APP_SOURCES needs it too (vtr_app's
# `n_sim` under TRACES has it), or the link fails (trace_names.py's Unclassable). `strip`
# or `objcopy` on the result drops the table.
# A project that only adds vtr's directories has none of vtr's variables in its own.
# LINES, which vtr_throw_trace gives: the line table too, for throw-trace's `print`.
function(vtr_trace_names)
  cmake_parse_arguments(A "LINES" "TARGET" "APP_SOURCES" ${ARGN})
  get_filename_component(root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
  get_property(python GLOBAL PROPERTY VTR_PYTHON)
  set(sources "")
  if(A_APP_SOURCES)
    set(sources --app-sources)
    foreach(s IN LISTS A_APP_SOURCES)
      cmake_path(ABSOLUTE_PATH s BASE_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} OUTPUT_VARIABLE s)
      list(APPEND sources ${s})
    endforeach()
    list(APPEND sources --source-root ${root})
  endif()
  if(A_LINES)
    list(APPEND sources --lines)
  endif()
  foreach(tool cxxfilt symbolizer objdump)
    if(NOT EXISTS /usr/bin/llvm-${tool}-20)
      message(FATAL_ERROR "${A_TARGET}: writing the functions' names into the program needs "
        "/usr/bin/llvm-${tool}-20. Install the package llvm-20.")
    endif()
  endforeach()
  get_target_property(options ${A_TARGET} LINK_OPTIONS)
  separate_arguments(flags UNIX_COMMAND "${CMAKE_EXE_LINKER_FLAGS} ${CMAKE_CXX_FLAGS}")
  if("${options};${flags}" MATCHES "(^|;)(-s|-Wl,-s|-Wl,--strip-all|LINKER:-s|LINKER:--strip-all)(;|$)")
    message(FATAL_ERROR "${A_TARGET}: linked with -s it has no functions' names to write into "
      "the program. Leave -s out: the names' table does not need the debug information.")
  endif()
  set(tool ${root}/tools/image-builder/trace_names.py)
  target_compile_options(${A_TARGET} PRIVATE -g)
  add_custom_command(TARGET ${A_TARGET} POST_BUILD
    COMMAND ${python} ${tool} --append $<TARGET_FILE:${A_TARGET}> ${sources} VERBATIM)
  # A change to the writer relinks, so the table is written again.
  set_property(TARGET ${A_TARGET} APPEND PROPERTY LINK_DEPENDS ${tool})
endfunction()

# vtr_throw_trace(TARGET)
# Everything a program needs so that vtr::throw_trace::print can say where an exception was
# thrown (decision 0257): links the capture and gives the program its names, files and lines.
# On Linux and in an image they are written into the program after its link, on Windows they
# are its .pdb file. A target from vtr_example or vtr_image, or any executable.
# A function and not a property of the capture's target: a library cannot give its users a
# step after their link.
function(vtr_throw_trace target)
  if(NOT TARGET vtr::throw-trace-capture)
    message(FATAL_ERROR "vtr_throw_trace(${target}): add libraries/core/throw-trace first")
  endif()
  target_link_libraries(${target} PRIVATE vtr::throw-trace-capture)
  if(WIN32)
    target_compile_options(${target} PRIVATE -g)
    target_link_options(${target} PRIVATE LINKER:/debug LINKER:/opt:ref)
  elseif(VTR_FREESTANDING)
    set_target_properties(${target} PROPERTIES VTR_TRACE_LINES ON) # read by vtr_uefi_image
  else()
    vtr_trace_names(TARGET ${target} LINES)
  endif()
endfunction()

# libFuzzer target with VTR_FUZZ; otherwise a test that replays the corpus directory, which a
# build without tests does not have.
function(vtr_fuzz)
  cmake_parse_arguments(A "" "NAME;CORPUS" "SOURCES;DEPS" ${ARGN})
  if(VTR_FREESTANDING OR NOT (VTR_FUZZ OR VTR_BUILD_TESTS))
    return()
  endif()
  set(deps "")
  foreach(d IN LISTS A_DEPS)
    vtr_require(${d})
    vtr_target_name(${d} dt)
    list(APPEND deps ${dt})
  endforeach()
  add_executable(${A_NAME} ${A_SOURCES})
  target_link_libraries(${A_NAME} PRIVATE ${deps})
  _vtr_link_common(${A_NAME})
  # <binary>.corpus names the seed corpus, for tools/ci.sh fuzz and tools/fuzz/campaign.py.
  file(GENERATE OUTPUT $<TARGET_FILE:${A_NAME}>.corpus CONTENT "${A_CORPUS}\n")
  if(VTR_FUZZ)
    target_compile_options(${A_NAME} PRIVATE -fsanitize=fuzzer)
    target_link_options(${A_NAME} PRIVATE -fsanitize=fuzzer)
  else()
    vtr_require(testing)
    target_link_libraries(${A_NAME} PRIVATE vtr_fuzz_replay)
    if(WIN32)
      # A Windows program does not know this system's absolute paths; a relative one
      # reaches the same file through the working directory WSL gives it.
      file(RELATIVE_PATH A_CORPUS "${CMAKE_CURRENT_BINARY_DIR}" "${A_CORPUS}")
    endif()
    add_test(NAME ${A_NAME}_replay COMMAND ${A_NAME} ${A_CORPUS})
    # Most replays end within a second and the longest takes 17 (netstack_input, on Windows).
    # One that hangs must not hold a gate for an hour.
    math(EXPR limit "60 * ${VTR_TEST_TIME_SCALE}")
    set_tests_properties(${A_NAME}_replay PROPERTIES TIMEOUT ${limit})
    _vtr_build_target(${A_NAME}_replay ${A_NAME})
  endif()
endfunction()

# Writes <build>/vtr-manifest.json once at the end of the top-level configure, and only
# when its content changes: the footprint tests name it, so its stat is in their
# fingerprints, and a rewrite with the same bytes would stale them at the next stage's
# configure.
function(vtr_write_manifest)
  get_property(entries GLOBAL PROPERTY VTR_MANIFEST_ENTRIES)
  string(REPLACE ";" ",\n" body "${entries}")
  set(A_m "${CMAKE_BINARY_DIR}/vtr-manifest.json")
  file(WRITE "${A_m}.tmp" "[\n${body}\n]\n")
  execute_process(COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${A_m}.tmp" "${A_m}")
  file(REMOVE "${A_m}.tmp")
endfunction()

# A guest has no use for it, but for the footprint gates of vtr's own tests.
if(NOT VTR_IS_GUEST OR VTR_BUILD_TESTS)
  cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL vtr_write_manifest)
endif()
if(WIN32)
  cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _vtr_guard_networks "${VTR_ROOT}")
endif()
