# Contour as an effect of a Windows output (README.md), added by tests/windows.
vtr_require(audio-effect-windows) # which brings vtr_audio_effect
vtr_audio_effect(NAME contour_effect SOURCES contour_effect.cpp VERSION 0.1 DEPS contour)
vtr_test(NAME contour_windows_test SOURCES contour_windows_test.cpp
  DEPS audio-effect-windows contour)
if(TARGET contour_windows_test)
  add_dependencies(contour_windows_test contour_effect)
endif()
