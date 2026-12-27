// The C functions against this machine's own, at every small size, place in a word and overlap.
#include <algorithm>
#include <cstring>
#include <memory>
#include <vector>
#include <vtr/c_functions/c_functions.hpp>
#include <vtr/testing/testing.hpp>

namespace {

namespace functions = vtr::c_functions;
constexpr std::size_t sizes = 70, places = 17; // of more than four words, and of two
constexpr std::size_t room = sizes + 2 * places;

using bytes = std::vector<unsigned char>;
bytes numbered() {
  bytes out(room);
  for (std::size_t i = 0; i < room; ++i)
    out[i] = static_cast<unsigned char>(i * 37 + 11);
  return out;
}

} // namespace

TEST_CASE("c-functions: copy gives the bytes, no more, and returns where they are") {
  const bytes from = numbered();
  int wrong = 0;
  for (std::size_t size = 0; size < sizes; ++size)
    for (std::size_t in = 0; in < places; ++in)
      for (std::size_t out = 0; out < places; ++out) {
        bytes ours(room, 0xee), theirs(room, 0xee);
        wrong += functions::copy(&ours[out], &from[in], size) != &ours[out];
        std::memcpy(&theirs[out], &from[in], size);
        wrong += ours != theirs;
      }
  CHECK_EQ(wrong, 0);
}

TEST_CASE("c-functions: move gives what was there, however the two overlap") {
  int wrong = 0;
  for (std::size_t size = 0; size < sizes; ++size)
    for (std::size_t in = 0; in < places; ++in)
      for (std::size_t out = 0; out < places; ++out) {
        bytes ours = numbered(), theirs = numbered();
        wrong += functions::move(&ours[out], &ours[in], size) != &ours[out];
        std::memmove(&theirs[out], &theirs[in], size);
        wrong += ours != theirs;
      }
  CHECK_EQ(wrong, 0);
}

TEST_CASE("c-functions: fill writes the value's low byte") {
  int wrong = 0;
  for (std::size_t size = 0; size < sizes; ++size)
    for (std::size_t out = 0; out < places; ++out)
      for (const int value : {0, 1, 0x80, 0xff, 0x1234, -2}) {
        bytes ours = numbered(), theirs = numbered();
        wrong += functions::fill(&ours[out], value, size) != &ours[out];
        std::memset(&theirs[out], value, size);
        wrong += ours != theirs;
      }
  CHECK_EQ(wrong, 0);
}

TEST_CASE("c-functions: compare finds the first byte that differs, as a number without a sign") {
  const bytes one = numbered();
  int wrong = 0;
  for (std::size_t size = 0; size < sizes; ++size)
    for (std::size_t at = 0; at < places; ++at) {
      wrong += functions::compare(&one[at], &one[at], size) != 0;
      for (std::size_t different = 0; different < size + 2; ++different) {
        bytes other = one;
        other[at + different] ^= 0x80;
        // What comes after it says the opposite.
        if (at + different + 1 < room)
          other[at + different + 1] = one[at + different] < 0x80 ? 0 : 0xff;
        const int ours = functions::compare(&one[at], &other[at], size);
        const int theirs = std::memcmp(&one[at], &other[at], size);
        wrong += (ours < 0) != (theirs < 0) || (ours > 0) != (theirs > 0);
      }
    }
  CHECK_EQ(wrong, 0);
}

TEST_CASE("c-functions: find gives the first, and nothing past the size") {
  bytes in(room, 1);
  in[5] = in[9] = 0xfe;
  CHECK(functions::find(in.data(), 0xfe, room) == &in[5]);
  CHECK(functions::find(in.data(), -2, room) == &in[5]); // of an int only the low byte counts
  CHECK(functions::find(in.data(), 0xfe, 6) == &in[5]);
  CHECK(functions::find(in.data(), 0xfe, 5) == nullptr);
  CHECK(functions::find(nullptr, 0, 0) == nullptr);
}

TEST_CASE("c-functions: length counts to the end, and reads no further") {
  for (std::size_t size = 0; size < sizes; ++size) {
    const std::unique_ptr<char[]> exact(new char[size + 1]);
    std::fill_n(exact.get(), size, '\xff');
    exact[size] = '\0';
    CHECK_EQ(functions::length(exact.get()), size);
  }
}

TEST_CASE("c-functions: none reads or writes past its size") {
  // Blocks of the heap of exactly the size, for the sanitizer to watch.
  for (std::size_t size = 1; size < sizes; ++size) {
    const std::unique_ptr<unsigned char[]> a(new unsigned char[size]);
    const std::unique_ptr<unsigned char[]> b(new unsigned char[size]);
    functions::fill(a.get(), 7, size);
    functions::copy(b.get(), a.get(), size);
    functions::move(a.get(), b.get(), size);
    CHECK_EQ(functions::compare(a.get(), b.get(), size), 0);
    CHECK(functions::find(a.get(), 8, size) == nullptr);
  }
}
