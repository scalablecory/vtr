# Contour as an effect of a Windows output (README.md), added by tests/windows.
vtr_require(audio-effect-windows) # which brings vtr_audio_effect
vtr_audio_effect(NAME contour_effect SOURCES contour_effect.cpp VERSION 0.1 DEPS contour)
if(VTR_BUILD_TESTS)
  # For the virtual machine of tools/winvm: how loud an output is says which of these runs.
  vtr_audio_effect(NAME quieter_effect SOURCES machine/quieter_effect.cpp DEPS audio)
  vtr_audio_effect(NAME vendor_effect SOURCES machine/vendor_effect.cpp DEPS audio)
  # What another program of the user could lay beside contour.exe.
  add_library(plant MODULE machine/plant.cpp)
  target_link_libraries(plant PRIVATE vtr_warnings vtr_profile)
  set_target_properties(plant PROPERTIES PREFIX "")
endif()
vtr_test(NAME contour_windows_test SOURCES contour_windows_test.cpp
  DEPS audio-effect-windows contour)
vtr_test(NAME contour_command_test
  SOURCES contour_command_test.cpp contour_command.cpp contour_install.cpp
  DEPS audio-effect-windows contour)
vtr_benchmark(NAME contour_effect_bench SOURCES contour_effect_bench.cpp
  DEPS audio-effect contour)
if(TARGET contour_command_test)
  # The file, for the test to read: a path would be one of Linux in a program of Windows.
  configure_file(contour_help.out contour_help.out COPYONLY)
endif()
foreach(user IN ITEMS contour_windows_test contour_command_test)
  if(TARGET ${user})
    add_dependencies(${user} contour_effect)
  endif()
endforeach()
# contour.exe. No test starts it, since it can change the computer: that is for tools/winvm.
vtr_example(NAME contour
  SOURCES contour.cpp contour_command.cpp contour_dll.cpp contour_install.cpp elevation.cpp
  DEPS audio-effect-windows contour)
# For the virtual machine: an installation that ends in the middle.
vtr_example(NAME cut_off SOURCES machine/cut_off.cpp contour_dll.cpp
  DEPS audio-effect-windows contour)
vtr_carries_effect(contour contour_effect contour_dll.cpp)
vtr_carries_effect(cut_off contour_effect contour_dll.cpp)
if(TARGET contour)
  target_link_options(contour PRIVATE -municode) # it begins at wmain
  # It may run with an administrator's rights from a folder that everybody can write to: the
  # DLLs that it is linked with come from System32 (LOAD_LIBRARY_SEARCH_SYSTEM32), and none
  # from a folder contour.exe.local, which a program with a manifest inside does not look at.
  target_link_libraries(contour PRIVATE
    -Wl,/DEPENDENTLOADFLAG:0x800 -Wl,/MANIFEST:EMBED)
  # That flag does not reach the DLLs which these load in turn, before the program begins:
  # ncrypt.dll takes an ntasn1.dll from beside contour.exe. So they are loaded when they are
  # first called, behind `start_safely`. The others are of those that Windows itself has loaded
  # already ("KnownDLLs"). tools/winvm tries it with each name that System32 has.
  foreach(later IN ITEMS cfgmgr32 crypt32 ncrypt newdev setupapi shell32)
    target_link_libraries(contour PRIVATE -Wl,/DELAYLOAD:${later}.dll)
  endforeach()
  target_link_libraries(contour PRIVATE delayimp)
  vtr_test(NAME contour_program_test SOURCES contour_program_test.cpp DEPS core)
  if(TARGET contour_program_test)
    add_dependencies(contour_program_test contour)
  endif()
endif()
