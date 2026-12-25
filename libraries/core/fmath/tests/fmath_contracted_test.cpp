// The tests of fmath once more, compiled as a program that does not set -ffp-contract=off: the
// compiler joins multiplications and additions (CMakeLists.txt sets the options). The bounds
// hold there, too; what may differ from a constant is the last digit.
#include "fmath_angles_test.cpp"
#include "fmath_test.cpp"
