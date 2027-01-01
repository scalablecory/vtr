// vtr::out_of_memory: what its last line says; and which exceptions end_on_bad_alloc ends the
// program for.
#include <vtr/core/bad_alloc.hpp>
#include <vtr/core/out_of_memory.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

#include <cstdint>
#include <exception>
#include <new>
#include <stdexcept>
#include <string>

using vtr::testing::panics_saying;
using vtr::testing::panics_with;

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

TEST_CASE("out_of_memory: without a size it names the source alone, and a long name is cut") {
  const auto [ended, text] = panics_with([] { vtr::out_of_memory("operator new"); });
  CHECK(ended);
  CHECK(text.find("out of memory: operator new") != std::string::npos);
  CHECK(text.find("bytes") == std::string::npos);
  const std::string name(200, 'x');
  const auto [cut_ended, cut] = panics_with([&] { vtr::out_of_memory(name.c_str()); });
  CHECK(cut_ended);
  CHECK(cut.find("out of memory: " + std::string(47, 'x')) != std::string::npos);
  CHECK(cut.find(std::string(48, 'x')) == std::string::npos);
}

namespace {
void throws_no_memory() { throw std::bad_alloc(); }
void throws_no_length() { throw std::bad_array_new_length(); }
void throws_another() { throw std::logic_error("no bulb in it"); }
void throws_a_number() { throw 7; }

// Called through a pointer that the compiler cannot look through, so each catch stays.
using thrower = void (*volatile)();

void catches_any(thrower& fails) {
  try {
    fails();
  } catch (...) {
    vtr::end_on_bad_alloc();
  }
}
void catches_std(thrower& fails) {
  try {
    fails();
  } catch (const std::exception& thrown) {
    vtr::end_on_bad_alloc(&thrown);
  }
}
} // namespace

TEST_CASE("end_on_bad_alloc: ends the program for a bad_alloc, also for a length that is none") {
  for (const auto caught : {&catches_any, &catches_std}) {
    thrower no_memory = &throws_no_memory;
    CHECK(panics_saying("out of memory: operator new", [&] { caught(no_memory); }));
    thrower no_length = &throws_no_length;
    CHECK(panics_saying("out of memory: operator new", [&] { caught(no_length); }));
  }
}

TEST_CASE("end_on_bad_alloc: any other exception, and none, is nothing to it") {
  thrower another = &throws_another;
  catches_any(another);
  catches_std(another);
  thrower number = &throws_a_number;
  catches_any(number);
  vtr::end_on_bad_alloc(nullptr);
  // The exception that is handled stays the one that it was.
  bool same = false;
  try {
    another();
  } catch (...) {
    vtr::end_on_bad_alloc();
    try {
      throw;
    } catch (const std::logic_error& thrown) {
      same = thrown.what() == std::string("no bulb in it");
    }
  }
  CHECK(same);
}
