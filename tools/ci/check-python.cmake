# Standalone cmake -P only: never repeat discovery inside the build directory graph.
cmake_minimum_required(VERSION 3.28)
if(NOT CMAKE_SCRIPT_MODE_FILE)
  message(FATAL_ERROR "check-python.cmake must run with cmake -P")
endif()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
execute_process(COMMAND "${Python3_EXECUTABLE}" -c
  [[import sys, numpy, scipy
from scipy.signal.windows import tukey
from scipy.optimize import minimize_scalar
print('Audio prerequisites:', sys.executable, numpy.__version__, scipy.__version__)
]]
  COMMAND_ERROR_IS_FATAL ANY)
