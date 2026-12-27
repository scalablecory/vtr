// The same functions on a PC, by names of their own, as the C library there has the usual ones.
#include <cstdio>
#include <vtr/c_functions/c_functions.hpp>

int main() {
  char text[] = "one two three";
  vtr::c_functions::move(text + 4, text, 9); // the two overlap
  std::puts(text);
  return vtr::c_functions::length(text) == 13 ? 0 : 1;
}
