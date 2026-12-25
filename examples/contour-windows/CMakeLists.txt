# Contour as an effect of a Windows output (README.md), added by tests/windows.
vtr_require(audio-effect-windows) # which brings vtr_audio_effect
vtr_audio_effect(NAME contour_effect SOURCES contour_effect.cpp VERSION 0.1 DEPS contour)
if(VTR_BUILD_TESTS)
  # For the virtual machine of tools/winvm: how loud an output is says which of these runs.
  vtr_audio_effect(NAME quieter_effect SOURCES machine/quieter_effect.cpp DEPS audio)
  vtr_audio_effect(NAME vendor_effect SOURCES machine/vendor_effect.cpp DEPS audio)
endif()
vtr_test(NAME contour_windows_test SOURCES contour_windows_test.cpp
  DEPS audio-effect-windows contour)
vtr_test(NAME contour_command_test SOURCES contour_command_test.cpp contour_command.cpp
  DEPS audio-effect-windows contour)
foreach(user IN ITEMS contour_windows_test contour_command_test)
  if(TARGET ${user})
    add_dependencies(${user} contour_effect)
  endif()
endforeach()
# contour.exe. Its test asks for the help alone: `status` would print this computer's outputs.
vtr_example(NAME contour SOURCES contour.cpp contour_command.cpp
  DEPS audio-effect-windows contour OUTPUT contour_help.out ARGS help)
if(TARGET contour)
  target_link_options(contour PRIVATE -municode) # it begins at wmain
endif()
