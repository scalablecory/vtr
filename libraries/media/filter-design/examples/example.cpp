#include <array>
#include <vtr/filter_design/design.hpp>
int main() { return vtr::filter_design::peaking(48000, 1000, .707, 3) ? 0 : 1; }
