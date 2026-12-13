# The shipped TLS image's credentials (web_app_uefi_tls; M4 item 3, review M4RR-4). Two
# cache variables, and no default between them:
#   VTR_WEB_APP_TLS_CREDENTIALS            a deployment's credentials header (the format is
#                                          test_credentials.hpp's): compiled in as is.
#   VTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS  ON: none is named, and the build is asked to make
#                                          throwaway ones for this build tree (fresh random
#                                          keys, `web_app_credentials.py --throwaway`). No
#                                          client trusts their root (ci_ca.pem in the build
#                                          tree): for CI and development only. The image says
#                                          so on its console at boot.
# With neither, configuring fails: a deployer who forgets the credentials gets an error,
# not an image serving certificates nobody chose. The presets that build the images
# (kvm-x86_64, qemu-aarch64) set the throwaway option. The choice is a function, so that
# m1_tls_credentials_required can run it in script mode (cmake -P this file).
set(VTR_WEB_APP_TLS_CREDENTIALS "" CACHE FILEPATH
  "A deployment's TLS credentials header for the shipped web_app_uefi_tls")
option(VTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS
  "Build web_app_uefi_tls with throwaway TLS credentials no client trusts (CI and development only) when VTR_WEB_APP_TLS_CREDENTIALS is empty"
  OFF)

# Sets `out` to "deployment" or "throwaway"; fails when neither is configured.
function(web_app_tls_credentials_choice out)
  if(VTR_WEB_APP_TLS_CREDENTIALS)
    set(${out} deployment PARENT_SCOPE)
  elseif(VTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS)
    set(${out} throwaway PARENT_SCOPE)
  else()
    message(FATAL_ERROR "web-app: the shipped TLS image (web_app_uefi_tls) has no credentials. "
      "Name a deployment's credentials header with -DVTR_WEB_APP_TLS_CREDENTIALS=<header> "
      "(the format is examples/web-app/test_credentials.hpp's), or ask for throwaway ones "
      "that no client trusts, for CI or development, with "
      "-DVTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS=ON (the kvm-x86_64 and qemu-aarch64 presets "
      "set it: configure with --preset again).")
  endif()
endfunction()

if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
  web_app_tls_credentials_choice(choice)
  message(STATUS "web-app TLS credentials: ${choice}")
endif()
