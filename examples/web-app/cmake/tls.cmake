# The TLS builds (M4, https.hpp): HTTP on port 80 and HTTPS on 443 at once, one connection
# budget, on every composition that has one: the UEFI images on virtio-net (uefi.cpp),
# the Linux sockets and TAP builds (the TLS twin, m1_sim_https, is twins.cmake's).
# Separate targets: the plaintext builds link no TLS (their footprint gates).
if(VTR_FREESTANDING AND VTR_PLATFORM MATCHES "^(x86_64|aarch64)-uefi$")
  include(${VTR_ROOT}/cmake/vtr-app.cmake)
  # The UEFI TLS images' credentials header is configuration with no default (uefi.cpp does
  # not compile without one). web_app_uefi_tls_test has the public test credentials and
  # /stats; the shipped web_app_uefi_tls has neither: it refuses the test credentials at
  # compile time (credentials_check.hpp) and takes the header VTR_WEB_APP_TLS_CREDENTIALS
  # names, or, only when VTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS asks for them, throwaway
  # credentials made for this build tree (fresh random keys, `web_app_credentials.py
  # --throwaway`) so CI builds and boots it. With neither, configuring fails
  # (credentials.cmake).
  vtr_app_uefi(NAME web_app_uefi_tls_test SOURCES uefi.cpp DEPS ${web_app_deps} tls tls-stream)
  target_compile_definitions(web_app_uefi_tls_test PRIVATE VTR_WEB_APP_TLS VTR_WEB_APP_TLS_TEST
    VTR_WEB_APP_TLS_CREDENTIALS="test_credentials.hpp")
  include(${CMAKE_CURRENT_SOURCE_DIR}/credentials.cmake)
  web_app_tls_credentials_choice(m1_tls_choice)
  set(m1_tls_ca "")
  if(m1_tls_choice STREQUAL "deployment")
    set(m1_tls_credentials ${VTR_WEB_APP_TLS_CREDENTIALS})
  else()
    set(m1_tls_credentials ${CMAKE_CURRENT_BINARY_DIR}/ci_credentials.hpp)
    set(m1_tls_ca ${CMAKE_CURRENT_BINARY_DIR}/ci_ca.pem)
    add_custom_command(OUTPUT ${m1_tls_credentials} ${m1_tls_ca}
      COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/crypto-vectors/web_app_credentials.py
        --throwaway ${m1_tls_credentials} ${m1_tls_ca}
      DEPENDS ${VTR_ROOT}/tools/crypto-vectors/web_app_credentials.py
      COMMENT "web-app: throwaway TLS credentials for the shipped TLS image")
  endif()
  vtr_app_uefi(NAME web_app_uefi_tls SOURCES uefi.cpp ${m1_tls_credentials}
    DEPS ${web_app_deps} tls tls-stream)
  target_compile_definitions(web_app_uefi_tls PRIVATE VTR_WEB_APP_TLS
    VTR_WEB_APP_TLS_CREDENTIALS="${m1_tls_credentials}")
  if(m1_tls_choice STREQUAL "throwaway") # asked for: credentials_check.hpp lets them through
    target_compile_definitions(web_app_uefi_tls PRIVATE VTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS)
  endif()
  if(VTR_BUILD_TESTS)
    # The TLS images: TLS's server side and the DRBG, nothing of io_uring or storage, and
    # nothing of the host's self-signed identity or x509's writer (credentials are given:
    # web::https<web::tls_credentials>).
    foreach(v "" "_test") # m1_footprint_uefi_tls (shipped) and m1_footprint_uefi_tls_test
      add_test(NAME m1_footprint_uefi_tls${v} COMMAND ${Python3_EXECUTABLE}
        ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:web_app_uefi_tls${v}>
        ${m1_require_tls} --forbid "vtr::uring::" --forbid "vtr::block::" --forbid "vtr::e1000::"
        --forbid "serve_bulk" --require "vtr::virtio::" --require "stack::on_tcp"
        --forbid "web_host::self_signed" --forbid "vtr::x509::der::writer"
        ${m1_forbid_ipv6})
      set_tests_properties(m1_footprint_uefi_tls${v} PROPERTIES
        LABELS "m1;footprint;build-target:web_app_uefi_tls${v}")
    endforeach()
    # The TLS test image boots, takes a lease, answers mDNS, serves HTTP on 80 and HTTPS on
    # 443 to curl (TLS 1.3, the test root, a chain with an intermediate), both at once and
    # each under a flood of the other, with peers that vanish after the handshake, and again
    # after a link flap.
    add_test(NAME m1_uefi_https COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py
      uefi $<TARGET_FILE_DIR:web_app_uefi_tls_test>/web_app_uefi_tls_test.img --https
      --arch ${VTR_UEFI_ARCH})
    set_tests_properties(m1_uefi_https PROPERTIES
      LABELS "netns;m1;qemu;build-target:web_app_uefi_tls_test" TIMEOUT 300)
    # The shipped TLS image with the build tree's throwaway credentials: the same, and no
    # /stats on either port.
    if(m1_tls_ca)
      add_test(NAME m1_uefi_https_shipped COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py
        uefi $<TARGET_FILE_DIR:web_app_uefi_tls>/web_app_uefi_tls.img --https --shipped
        --ca ${m1_tls_ca} --arch ${VTR_UEFI_ARCH})
      set_tests_properties(m1_uefi_https_shipped PROPERTIES # the image's build makes the CA too
        LABELS "netns;m1;qemu;build-target:web_app_uefi_tls" TIMEOUT 300)
    endif()
  endif()
elseif(NOT VTR_FREESTANDING)
  vtr_example(NAME web_app_linux_tls SOURCES linux_sockets.cpp
    DEPS ${web_app_deps} uring random-linux ${web_app_tls_deps} log-linux)
  # As for the plaintext TAP builds: web_app_tap_tls ships without /stats,
  # web_app_tap_tls_test has it.
  set(tap_tls_deps ${web_app_deps} dhcp netstack uring random-linux ${web_app_tls_deps})
  vtr_example(NAME web_app_tap_tls SOURCES linux_tap.cpp DEPS ${tap_tls_deps})
  vtr_example(NAME web_app_tap_tls_test SOURCES linux_tap.cpp DEPS ${tap_tls_deps})
  # The HTTPS server is the web host's, and so are the credentials read from files
  # (<vtr/web_host/linux_tls.hpp>; decision 0103).
  foreach(t web_app_linux_tls web_app_tap_tls web_app_tap_tls_test)
    if(TARGET ${t})
      target_compile_definitions(${t} PRIVATE VTR_WEB_APP_TLS)
      target_include_directories(${t} PRIVATE ${VTR_ROOT}/platforms/web-host/linux/include
        ${VTR_ROOT}/platforms/web-host/common/include)
    endif()
  endforeach()
  if(TARGET web_app_tap_tls_test)
    target_compile_definitions(web_app_tap_tls_test PRIVATE VTR_WEB_APP_TLS_TEST)
  endif()
  if(VTR_COMPILE_TESTS)
    # A shipped build refuses the public test credentials at compile time: case 0 (a test
    # build) compiles, case 1 (a shipped one) must not. Cases 2 and 3: throwaway credentials
    # in a shipped build that did not ask for them must not compile; with
    # VTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS they do.
    foreach(n 0 1 2 3)
      add_test(NAME m1_tls_credentials_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
        -fsyntax-only -DVTR_CASE=${n} ${CMAKE_CURRENT_SOURCE_DIR}/tests/credentials_refused.cpp)
      set_tests_properties(m1_tls_credentials_refused_${n} PROPERTIES LABELS "m1;build-nothing")
    endforeach()
    set_tests_properties(m1_tls_credentials_refused_1 m1_tls_credentials_refused_2 PROPERTIES
      WILL_FAIL TRUE)
  endif()
  if(VTR_BUILD_TESTS)
    # Configuring the shipped TLS image without credentials fails: neither variable set
    # must fail, the throwaway option alone must not.
    add_test(NAME m1_tls_credentials_required COMMAND ${CMAKE_COMMAND}
      -P ${CMAKE_CURRENT_SOURCE_DIR}/credentials.cmake)
    add_test(NAME m1_tls_credentials_throwaway_asked COMMAND ${CMAKE_COMMAND}
      -DVTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS=ON -P ${CMAKE_CURRENT_SOURCE_DIR}/credentials.cmake)
    set_tests_properties(m1_tls_credentials_required m1_tls_credentials_throwaway_asked
      PROPERTIES LABELS "m1;build-nothing")
    set_tests_properties(m1_tls_credentials_required PROPERTIES
      PASS_REGULAR_EXPRESSION "CMake Error at [^\n]*credentials[.]cmake")
    set_tests_properties(m1_tls_credentials_throwaway_asked PROPERTIES
      PASS_REGULAR_EXPRESSION "web-app TLS credentials: throwaway")
  endif()
  if(TARGET web_app_linux_tls AND VTR_BUILD_TESTS)
    vtr_test(NAME host_https_reason_test SOURCES tests/host_https_reason_test.cpp
      DEPS core pools random ${web_app_tls_deps} http web log-linux telemetry TIMEOUT 30)
    target_include_directories(host_https_reason_test PRIVATE
      ${VTR_ROOT}/platforms/web-host/common/include)
    target_compile_definitions(host_https_reason_test PRIVATE VTR_WEB_APP_TLS_TEST)
    vtr_test(NAME host_https_slot_test SOURCES tests/host_https_slot_test.cpp
      DEPS async-io core pools random ${web_app_tls_deps} http web telemetry TIMEOUT 30)
    target_include_directories(host_https_slot_test PRIVATE
      ${VTR_ROOT}/platforms/web-host/common/include)
    target_compile_definitions(host_https_slot_test PRIVATE VTR_WEB_APP_TLS_TEST)
    add_test(NAME host_https_reason_carrier COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/host_https_reason_carrier_test.py
      $<TARGET_FILE:host_https_reason_test>)
    set_tests_properties(host_https_reason_carrier PROPERTIES
      LABELS "m1;build-target:host_https_reason_test" TIMEOUT 30)
    set(reason_flags ${CMAKE_CURRENT_BINARY_DIR}/host_https_reason_flags.rsp)
    set(reason_includes "$<TARGET_PROPERTY:host_https_reason_test,INCLUDE_DIRECTORIES>")
    set(reason_definitions "$<TARGET_PROPERTY:host_https_reason_test,COMPILE_DEFINITIONS>")
    file(GENERATE OUTPUT ${reason_flags} CONTENT
      "-I$<JOIN:${reason_includes},\n-I>\n$<$<BOOL:${reason_definitions}>:-D$<JOIN:${reason_definitions},\n-D>>\n")
    if(VTR_COMPILE_TESTS)
      add_test(NAME host_https_reason_throwing_refused COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
        -fsyntax-only -DVTR_HOST_HTTPS_THROWING_REPORT @${reason_flags}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/host_https_reason_test.cpp)
      set_tests_properties(host_https_reason_throwing_refused PROPERTIES
        LABELS "m1;build-nothing" TIMEOUT 30
        PASS_REGULAR_EXPRESSION "handshake_error must be noexcept")
      foreach(n RANGE 2)
        add_test(NAME host_https_temporary_chain_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
          -fsyntax-only -DVTR_CASE=${n} @${reason_flags}
          ${CMAKE_CURRENT_SOURCE_DIR}/tests/temporary_chain_refused.cpp)
        set_tests_properties(host_https_temporary_chain_${n} PROPERTIES
          LABELS "m1;build-nothing" TIMEOUT 60)
      endforeach()
      set_tests_properties(host_https_temporary_chain_1 host_https_temporary_chain_2 PROPERTIES
        PASS_REGULAR_EXPRESSION "deleted (function|constructor)")
    endif()
    add_test(NAME host_https_diagnostics COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/host_https_diagnostics_test.py)
    set_tests_properties(host_https_diagnostics PROPERTIES LABELS "m1;build-nothing" TIMEOUT 30)
    # The TLS builds serve HTTP on 80 and HTTPS on 443 (curl, TLS 1.3, a certificate made
    # fresh for vtr.local), both at once and each under a flood of the other.
    if(VTR_URING_RUNS)
      add_test(NAME host_https_reason_success COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/host_https_reason_success_test.py
        $<TARGET_FILE:web_app_linux_tls>)
      set_tests_properties(host_https_reason_success PROPERTIES
        LABELS "netns;m1;build-target:web_app_linux_tls" TIMEOUT 30)
      add_test(NAME m1_linux_sockets_https COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py linux-sockets $<TARGET_FILE:web_app_linux_tls> --https)
      add_test(NAME m1_linux_tap_https COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py linux-tap $<TARGET_FILE:web_app_tap_tls_test>
        --https)
      add_test(NAME m1_linux_tap_https_shipped COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py linux-tap $<TARGET_FILE:web_app_tap_tls>
        --https --shipped)
      set_tests_properties(m1_linux_sockets_https m1_linux_tap_https m1_linux_tap_https_shipped
        PROPERTIES LABELS "netns;m1" TIMEOUT 240)
      _vtr_build_target(m1_linux_sockets_https web_app_linux_tls)
      _vtr_build_target(m1_linux_tap_https web_app_tap_tls_test)
      _vtr_build_target(m1_linux_tap_https_shipped web_app_tap_tls)
      # A key that is not the leaf's, malformed key and chain files and port options that are
      # not ports are refused at startup, before anything is opened.
      add_test(NAME m1_tls_startup_refused COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/startup_refused.py $<TARGET_FILE:web_app_linux_tls>
        $<TARGET_FILE:web_app_tap_tls>)
      set_tests_properties(m1_tls_startup_refused PROPERTIES LABELS "m1" TIMEOUT 120)
      _vtr_build_target(m1_tls_startup_refused web_app_linux_tls)
      _vtr_build_target(m1_tls_startup_refused web_app_tap_tls)
    endif()
    # Positive controls: the TLS builds carry TLS's server side and the DRBG.
    add_test(NAME m1_footprint_linux_tls COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/footprint/footprint.py check
      $<TARGET_FILE:web_app_linux_tls> ${m1_require_tls} --require "vtr::uring::"
      --forbid "vtr::net::" --forbid "vtr::dhcp::")
    foreach(v "" "_test") # m1_footprint_tap_tls (shipped) and m1_footprint_tap_tls_test
      add_test(NAME m1_footprint_tap_tls${v} COMMAND ${Python3_EXECUTABLE}
        ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:web_app_tap_tls${v}>
        ${m1_require_tls} --require "vtr::net::stack" --require "vtr::dhcp::"
        --forbid "vtr::virtio::" --forbid "serve_bulk" ${m1_forbid_ipv6})
      set_tests_properties(m1_footprint_tap_tls${v} PROPERTIES
        LABELS "m1;footprint;build-target:web_app_tap_tls${v}")
    endforeach()
    set_tests_properties(m1_footprint_linux_tls PROPERTIES
      LABELS "m1;footprint;build-target:web_app_linux_tls")
  endif()
endif()
