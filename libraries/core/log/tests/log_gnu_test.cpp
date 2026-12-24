// Built with the compiler's extensions on, CMake's default (-std=gnu++23): __int128 is an
// integral type there, which 64-bit code would cut in silence.
#include <chrono>
#include <cstdint>
#include <type_traits>
#include <vtr/log/message.hpp>
#include <vtr/testing/testing.hpp>

#ifdef __STRICT_ANSI__
#error "build this file with CXX_EXTENSIONS ON"
#endif

namespace {
__extension__ using i128 = __int128;
__extension__ using u128 = unsigned __int128;
template <class T>
concept accepted = vtr::log::field_arg<T>;
enum counter : std::uint64_t {};
} // namespace

TEST_CASE("log: a 128-bit integer is no field") {
  CHECK(accepted<std::int64_t>);
  CHECK(accepted<const std::uint64_t&>);
  CHECK(accepted<bool>);
  CHECK(accepted<char>);
  CHECK(accepted<std::chrono::nanoseconds::rep>);
  CHECK(accepted<std::underlying_type_t<counter>>);
  CHECK(accepted<const char (&)[4]>);
  CHECK(!accepted<i128>);
  CHECK(!accepted<const u128&>);
  CHECK(!accepted<counter>); // an enum was none before either: pass its number
}
