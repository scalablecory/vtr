// What a write says (vtr/io/write_mode.hpp).
#include <type_traits>
#include <vtr/io/write_mode.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {
template <class A, class B>
concept combines = requires(A a, B b) { a | b; };

// As a stream takes it.
io::write_mode taken(io::write_mode mode) { return mode; }
} // namespace

TEST_CASE("write mode: each level is itself, with the end and without") {
  for (const io::write_level level : {io::more, io::write, io::flush}) {
    CHECK(taken(level).level() == level);
    CHECK(!taken(level).ends());
    CHECK(taken(level | io::end).level() == level);
    CHECK(taken(level | io::end).ends());
    CHECK(taken(io::end | level) == taken(level | io::end));
    CHECK(taken(level | io::end) != taken(level));
  }
  CHECK(taken(io::more) != taken(io::write));
  CHECK(taken(io::write) != taken(io::flush));
  CHECK(taken(io::flush) != taken(io::more));
}

TEST_CASE("write mode: two levels together do not compile, nor the end alone") {
  CHECK(!combines<io::write_level, io::write_level>);
  CHECK(!combines<io::write_mode, io::write_level>);
  CHECK(combines<io::write_level, io::end_mark>);
  CHECK(!std::is_convertible_v<io::end_mark, io::write_mode>);
  CHECK(!std::is_convertible_v<bool, io::write_mode>);
}
