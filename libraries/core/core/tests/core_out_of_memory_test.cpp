// vtr::out_of_memory: what its last line says.
#include <vtr/core/out_of_memory.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

#include <cstdint>
#include <string>

using vtr::testing::panics_saying;

TEST_CASE("out_of_memory: ends the program with the source and the bytes asked for") {
  CHECK(panics_saying("out of memory: page heap, 2097152 bytes",
                      [] { vtr::out_of_memory("page heap", 2097152); }));
  CHECK(panics_saying("out of memory: a pool, 0 bytes", [] { vtr::out_of_memory("a pool", 0); }));
}

TEST_CASE("out_of_memory: the longest number and a name that is too long fit") {
  const std::string name(200, 'x');
  const std::string said =
      "out of memory: " + std::string(47, 'x') + ", " + std::to_string(SIZE_MAX) + " bytes";
  CHECK(panics_saying(said.c_str(), [&] { vtr::out_of_memory(name.c_str(), SIZE_MAX); }));
}
