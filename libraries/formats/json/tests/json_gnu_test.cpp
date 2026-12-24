// Built with the compiler's extensions on, CMake's default (-std=gnu++23): __int128 is an
// integral type there, which 64-bit code would cut in silence.
#include <cstdint>
#include <vtr/json/bind.hpp>
#include <vtr/json/writer.hpp>
#include <vtr/testing/testing.hpp>

#ifdef __STRICT_ANSI__
#error "build this file with CXX_EXTENSIONS ON"
#endif

namespace {
__extension__ using i128 = __int128;
__extension__ using u128 = unsigned __int128;
template <class T>
concept writable = requires(vtr::json::writer& w, T v) { w.value(v); };
template <class T>
concept member = vtr::json::detail::integer_member<T>;
} // namespace

TEST_CASE("json: a 128-bit integer is neither a value nor a member") {
  CHECK(writable<std::int64_t>);
  CHECK(writable<std::uint64_t>);
  CHECK(member<std::int64_t>);
  CHECK(member<std::uint64_t>);
  CHECK(!writable<i128>);
  CHECK(!writable<u128>);
  CHECK(!member<i128>);
  CHECK(!member<u128>);
}
