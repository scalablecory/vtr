// Built with the compiler's extensions on, CMake's default (-std=gnu++23): __int128 is an
// integral type there, which 64-bit code would cut in silence.
#include <cstdint>
#include <vtr/nmea/writer.hpp>
#include <vtr/testing/testing.hpp>

#ifdef __STRICT_ANSI__
#error "build this file with CXX_EXTENSIONS ON"
#endif

namespace {
__extension__ using i128 = __int128;
__extension__ using u128 = unsigned __int128;
template <class T>
concept writable = requires(vtr::nmea::writer& w, T v) { w.field(v); };
} // namespace

TEST_CASE("nmea: a 128-bit integer is no field, not even as a character") {
  CHECK(writable<std::int64_t>);
  CHECK(writable<std::uint64_t>);
  CHECK(writable<char>);
  CHECK(!writable<i128>);
  CHECK(!writable<u128>);
}
