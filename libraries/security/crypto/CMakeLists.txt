cmake_minimum_required(VERSION 3.28)
project(vtr-crypto VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# One translation unit per algorithm, so a composition links only what it names (decision
# 0045's pay-for-use; crypto_footprint_tls_minimal checks it).
vtr_library(NAME crypto KIND portable DEPS core random SOURCES src/sha2.cpp
  src/chacha20_poly1305.cpp src/aes_gcm.cpp src/aes_x86.cpp src/aes_arm.cpp src/hmac_drbg.cpp
  src/x25519.cpp src/ecdh_p256.cpp src/ecdh_p384.cpp src/ecdsa_p256.cpp src/ecdsa_p384.cpp
  src/ed25519.cpp src/rsa_pkcs1.cpp src/rsa_pss.cpp src/box.cpp
  src/blake2b.cpp src/argon2.cpp src/passphrase_box.cpp src/password.cpp)
foreach(t hash aead crypto_overlap crypto_box crypto_keys aes_gcm drbg mp x25519 ecdsa
          crypto_signing ed25519 rsa crypto_argon2 crypto_passphrase crypto_password crypto_pbkdf2)
  # The public-key suites run every Wycheproof case at both limb widths: in a debug build
  # 37 s (ecdsa) and 32 s (rsa) alone, at load 15 (2026-12-12), and three times that under
  # ASan. They run as shards (crypto_ecdsa_test_1 to _6, crypto_rsa_test_1 to _4; every
  # case in one of them), each under 10 s on linux-gcc and 40 s on linux-asan.
  set(timeout 120)
  set(shards 1)
  if(t STREQUAL "ecdsa")
    set(timeout 60)
    set(shards 6)
  elseif(t STREQUAL "rsa")
    set(timeout 60)
    set(shards 4)
  elseif(t STREQUAL "ed25519")
    set(timeout 900)
  endif()
  string(REPLACE "crypto_crypto_" "crypto_" name "crypto_${t}_test")
  vtr_test(NAME ${name} SOURCES tests/${t}_test.cpp DEPS crypto TIMEOUT ${timeout}
           SHARDS ${shards})
  if(TARGET ${name})
    target_compile_definitions(${name} PRIVATE
      VTR_CRYPTO_VECTORS="${CMAKE_CURRENT_SOURCE_DIR}/tests/vectors")
  endif()
endforeach()
# It replaces operator new, which ThreadSanitizer's runtime defines.
if(NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize=thread")
  vtr_test(NAME crypto_passphrase_memory_test SOURCES tests/crypto_passphrase_memory_test.cpp
           DEPS crypto)
endif()
# A dropped answer to "is it genuine?" draws a warning: tests/crypto_dropped.cpp.
if(TARGET crypto_ed25519_test AND VTR_COMPILE_TESTS)
  set(dropped_flags ${CMAKE_CURRENT_BINARY_DIR}/crypto_dropped.rsp)
  file(GENERATE OUTPUT ${dropped_flags} CONTENT
    "-I$<JOIN:$<TARGET_PROPERTY:crypto_ed25519_test,INCLUDE_DIRECTORIES>,\n-I>\n")
  foreach(n RANGE 7)
    add_test(NAME crypto_dropped_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -Werror -DVTR_CASE=${n} @${dropped_flags}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/crypto_dropped.cpp)
    set_tests_properties(crypto_dropped_${n} PROPERTIES TIMEOUT 60 LABELS
      "build-nothing;compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/crypto_dropped.cpp")
    if(NOT n EQUAL 0)
      set_tests_properties(crypto_dropped_${n} PROPERTIES PASS_REGULAR_EXPRESSION "nodiscard")
    endif()
  endforeach()
  # A source that repeats itself does not compile where it would make a key, a nonce or a
  # signature: tests/crypto_predictable.cpp.
  foreach(n 0 1 2 3)
    add_test(NAME crypto_predictable_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -Werror -DVTR_CASE=${n} @${dropped_flags}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/crypto_predictable.cpp)
    set_tests_properties(crypto_predictable_${n} PROPERTIES TIMEOUT 60 LABELS
      "build-nothing;compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/crypto_predictable.cpp")
    if(NOT n EQUAL 0)
      set_tests_properties(crypto_predictable_${n} PROPERTIES
        PASS_REGULAR_EXPRESSION "same bytes again after a restart")
    endif()
  endforeach()
  # Content and name do not compile in each other's place, nor a weak cost without its name:
  # tests/crypto_lock_names.cpp.
  foreach(n RANGE 21)
    add_test(NAME crypto_lock_names_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -Werror -DVTR_CASE=${n} @${dropped_flags}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/crypto_lock_names.cpp)
    set_tests_properties(crypto_lock_names_${n} PROPERTIES TIMEOUT 60 LABELS
      "build-nothing;compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/crypto_lock_names.cpp")
    if(NOT n EQUAL 0)
      set_tests_properties(crypto_lock_names_${n} PROPERTIES
        PASS_REGULAR_EXPRESSION
          "error: (no matching|use of deleted|converting to|cannot bind rvalue|cannot convert|no viable conversion)")
    endif()
  endforeach()
endif()
# The constant-time check (tests/ct_test.cpp): memcheck with the secrets marked undefined.
# Valgrind cannot run sanitizer builds, nor a cross build under its emulator (the host's
# valgrind has no tool for another architecture, and none runs under qemu-user), so there
# it is not registered: under linux-aarch64 the planted control's failure to start would
# pass as the expected failure. Without valgrind it is registered as a skip (exit 77),
# never as a pass. There is no valgrind for Windows.
if(NOT VTR_FREESTANDING AND VTR_BUILD_TESTS AND NOT CMAKE_CXX_FLAGS MATCHES "sanitize"
   AND NOT CMAKE_CROSSCOMPILING_EMULATOR AND NOT WIN32)
  # The library's sources compiled again with the declassify hook active (the library
  # itself has it as a no-op), with the same flags as every target.
  get_target_property(crypto_sources vtr_crypto SOURCES)
  list(TRANSFORM crypto_sources PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/")
  add_executable(crypto_ct_test tests/ct_test.cpp ${crypto_sources})
  target_include_directories(crypto_ct_test PRIVATE
    $<TARGET_PROPERTY:vtr_crypto,INTERFACE_INCLUDE_DIRECTORIES>)
  target_link_libraries(crypto_ct_test PRIVATE vtr::core vtr::random)
  target_compile_definitions(crypto_ct_test PRIVATE
    VTR_CRYPTO_CT_HOOK="${CMAKE_CURRENT_SOURCE_DIR}/tests/ct_hook.hpp")
  _vtr_link_common(crypto_ct_test)
  # Review P10C-7: the code the shipping profiles compile, not only the preset's level.
  # The optimizer may turn a mask into a branch at one level and not another, so the
  # check also runs at -O2 and -Os (the release and constrained profiles' levels), at -O3
  # (CMake's Release) and with 32-bit limbs (the Cortex-M and RV32 arithmetic) at -O3. Each
  # is one more compile of the library. The machine code of other ISAs stays unchecked
  # (README).
  set(ct_variants crypto_ct_test)
  foreach(v O2 O3 Os limb32)
    add_executable(crypto_ct_test_${v} tests/ct_test.cpp ${crypto_sources})
    target_include_directories(crypto_ct_test_${v} PRIVATE
      $<TARGET_PROPERTY:vtr_crypto,INTERFACE_INCLUDE_DIRECTORIES>)
    target_link_libraries(crypto_ct_test_${v} PRIVATE vtr::core vtr::random)
    target_compile_definitions(crypto_ct_test_${v} PRIVATE
      VTR_CRYPTO_CT_HOOK="${CMAKE_CURRENT_SOURCE_DIR}/tests/ct_hook.hpp")
    _vtr_link_common(crypto_ct_test_${v})
    list(APPEND ct_variants crypto_ct_test_${v})
  endforeach()
  # Last on the command line, so they override the build type's level.
  target_compile_options(crypto_ct_test_O2 PRIVATE -O2)
  target_compile_options(crypto_ct_test_O3 PRIVATE -O3)
  target_compile_options(crypto_ct_test_Os PRIVATE -Os)
  target_compile_options(crypto_ct_test_limb32 PRIVATE -O3)
  target_compile_definitions(crypto_ct_test_limb32 PRIVATE VTR_CRYPTO_LIMB32=1)
  find_program(VTR_VALGRIND valgrind)
  foreach(t IN LISTS ct_variants)
    if(VTR_VALGRIND)
      set(vg ${VTR_VALGRIND} -q --error-exitcode=99 --track-origins=yes)
      add_test(NAME ${t} COMMAND ${vg} $<TARGET_FILE:${t}>)
      set_tests_properties(${t} PROPERTIES TIMEOUT 600 LABELS "build-target:${t}")
    else()
      add_test(NAME ${t} COMMAND sh -c "echo 'valgrind not found'; exit 77")
      set_tests_properties(${t} PROPERTIES SKIP_RETURN_CODE 77)
    endif()
  endforeach()
  if(VTR_VALGRIND)
    # The control: a planted secret-dependent branch must make the check fail.
    add_test(NAME crypto_ct_planted COMMAND ${vg} $<TARGET_FILE:crypto_ct_test> --planted)
    set_tests_properties(crypto_ct_planted PROPERTIES WILL_FAIL TRUE TIMEOUT 300
      LABELS "build-target:crypto_ct_test")
  endif()
endif()
# Review P10C-8: a target that guarantees AES-NI and PCLMULQDQ compiles no portable AES
# or GHASH; the AES-GCM tests built that way, and the binary checked for it. Only where
# the build host can run the instructions.
if(NOT VTR_FREESTANDING AND VTR_BUILD_TESTS AND CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64"
   AND NOT CMAKE_CROSSCOMPILING AND EXISTS /proc/cpuinfo)
  file(STRINGS /proc/cpuinfo cpu_flags REGEX "^flags" LIMIT_COUNT 1)
  if(cpu_flags MATCHES " aes " AND cpu_flags MATCHES " pclmulqdq " AND cpu_flags MATCHES " ssse3 ")
    get_target_property(crypto_sources_g vtr_crypto SOURCES)
    list(TRANSFORM crypto_sources_g PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/")
    vtr_test(NAME crypto_aes_gcm_guaranteed_test SOURCES tests/aes_gcm_test.cpp
      ${crypto_sources_g} DEPS core random)
    target_include_directories(crypto_aes_gcm_guaranteed_test PRIVATE
      $<TARGET_PROPERTY:vtr_crypto,INTERFACE_INCLUDE_DIRECTORIES>)
    target_compile_options(crypto_aes_gcm_guaranteed_test PRIVATE -maes -mpclmul -mssse3)
    target_compile_definitions(crypto_aes_gcm_guaranteed_test PRIVATE
      VTR_CRYPTO_VECTORS="${CMAKE_CURRENT_SOURCE_DIR}/tests/vectors")
    add_test(NAME crypto_footprint_aes_guaranteed COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check
      $<TARGET_FILE:crypto_aes_gcm_guaranteed_test> --forbid "portable_" --forbid "clmul32"
      --require "x86_ctr")
    set_tests_properties(crypto_footprint_aes_guaranteed PROPERTIES
      LABELS "footprint;build-target:crypto_aes_gcm_guaranteed_test" TIMEOUT 60)
  endif()
endif()
vtr_fuzz(NAME crypto_aead_fuzz SOURCES fuzz/aead_fuzz.cpp DEPS crypto testing
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_fuzz(NAME crypto_verify_fuzz SOURCES fuzz/verify_fuzz.cpp DEPS crypto random
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus_verify)
vtr_fuzz(NAME crypto_passphrase_fuzz SOURCES fuzz/passphrase_fuzz.cpp DEPS crypto
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus_passphrase)
vtr_fuzz(NAME crypto_password_fuzz SOURCES fuzz/password_fuzz.cpp DEPS crypto
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus_password)
vtr_benchmark(NAME crypto_bench SOURCES benchmarks/crypto_bench.cpp DEPS crypto random testing)
vtr_example(NAME crypto_first SOURCES examples/crypto_first.cpp DEPS crypto
  OUTPUT examples/crypto_first.out DRIVER examples/crypto_first.py FOOTPRINT crypto)
vtr_example(NAME crypto_webhook SOURCES examples/crypto_webhook.cpp DEPS crypto
  OUTPUT examples/crypto_webhook.out DRIVER examples/crypto_webhook.py)
vtr_example(NAME crypto_backup SOURCES examples/crypto_backup.cpp
  DEPS crypto random-system secrets-system OUTPUT examples/crypto_backup.out DRIVER examples/crypto_backup.py)
vtr_example(NAME crypto_vault SOURCES examples/crypto_vault.cpp
  DEPS crypto random-system secrets-system OUTPUT examples/crypto_vault.out DRIVER examples/crypto_vault.py)
if(TEST crypto_vault_runs) # 13 s on linux-gcc; the standalone build is not optimized, and takes 47 s
  set_tests_properties(crypto_vault_runs PROPERTIES TIMEOUT 180)
endif()
vtr_example(NAME crypto_update SOURCES examples/crypto_update.cpp DEPS crypto random-system
  OUTPUT examples/crypto_update.out)
# Pay-for-use (decision 0045): a composition with X25519 and ECDSA P-256 only links no
# P-384, Ed25519, RSA or AEAD code.
vtr_test(NAME crypto_tls_minimal_test SOURCES tests/crypto_tls_minimal_test.cpp DEPS crypto random)
if(TARGET crypto_tls_minimal_test)
  add_test(NAME crypto_footprint_tls_minimal COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:crypto_tls_minimal_test>
    --forbid "p384_params" --forbid "ed25519" --forbid "rsa_p" --forbid "rsa_public_op"
    --forbid "chacha20" --forbid "aes" --require "x25519" --require "p256_params"
    --require "hmac_drbg")
  set_tests_properties(crypto_footprint_tls_minimal PROPERTIES
    LABELS "footprint;build-target:crypto_tls_minimal_test" TIMEOUT 60)
endif()
