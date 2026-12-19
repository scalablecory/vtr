// A runtime compiled for five slots cannot supply a six-slot typed accessor.
#include <vtr/cxxabi/abi.hpp>

int main() { return static_cast<int>(vtr::cxxabi::configured_core_state<6>().uncaught); }
