#include <array>
#include <ctime>
#include <fstream>
#include <iterator>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vtr/core/address.hpp>
#include <vtr/core/crc32.hpp>
#include <vtr/core/endian.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/core/memory.hpp>
#include <vtr/core/upcase.hpp>
#include <vtr/core/utf16.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace {
struct item : vtr::list_hook, vtr::queue_hook {
  int v;
  explicit item(int x) : v(x) {}
};
} // namespace

// The address spaces do not mix (decision 0039).
static_assert(!std::is_convertible_v<vtr::bus_addr, vtr::phys_addr>);
static_assert(!std::is_convertible_v<vtr::phys_addr, vtr::dma_addr>);
static_assert(!std::is_convertible_v<std::uint64_t, vtr::phys_addr>);
static_assert(!std::is_constructible_v<vtr::phys_addr, vtr::bus_addr>);
static_assert(sizeof(vtr::dma_addr) == sizeof(std::uint64_t));

TEST_CASE("core: an address range's end is refused when it wraps") {
  using vtr::phys_addr;
  constexpr std::uint64_t top = ~std::uint64_t{0};
  CHECK(phys_addr{0x1000}.checked_end(0x1000) == phys_addr{0x2000});
  CHECK(phys_addr{top - 1}.checked_end(1) == phys_addr{top});
  CHECK(!phys_addr{top - 1}.checked_end(2).has_value()); // would end at 2^64
  CHECK(!phys_addr{top}.checked_end(top).has_value());
  CHECK(phys_addr{top}.checked_end(0) == phys_addr{top});
}

TEST_CASE("core: a window translates only ranges wholly inside it") {
  using win = vtr::address_window<vtr::bus_addr, vtr::phys_addr>;
  // Bus 0x1000_0000.. is CPU physical 0x40_0000_0000.., 256 MiB.
  constexpr win w{vtr::bus_addr{0x1000'0000}, vtr::phys_addr{0x40'0000'0000}, 0x1000'0000};
  CHECK(w.translate(vtr::bus_addr{0x1000'0000}, 0x1000) == vtr::phys_addr{0x40'0000'0000});
  CHECK(w.translate(vtr::bus_addr{0x1fff'f000}, 0x1000) == vtr::phys_addr{0x40'0fff'f000});
  CHECK(!w.translate(vtr::bus_addr{0x1fff'f000}, 0x1001).has_value()); // runs past the end
  CHECK(!w.translate(vtr::bus_addr{0x0fff'ffff}, 2).has_value());      // starts before it
  CHECK(!w.translate(vtr::bus_addr{0x2000'0000}, 0).has_value());      // one past it
  CHECK(w.translate(vtr::bus_addr{0x1fff'ffff}, 0) == vtr::phys_addr{0x40'0fff'ffff});
  CHECK(!w.translate(vtr::bus_addr{~std::uint64_t{0}}, ~std::uint64_t{0}).has_value());
  constexpr win empty{};
  CHECK(!empty.translate(vtr::bus_addr{0}, 0).has_value());
  // A window whose target would run past 2^64 refuses the part that does.
  constexpr win high{vtr::bus_addr{0}, vtr::phys_addr{~std::uint64_t{0} - 0xff}, 0x1000};
  CHECK(high.translate(vtr::bus_addr{0}, 0x80) == vtr::phys_addr{~std::uint64_t{0} - 0xff});
  CHECK(!high.translate(vtr::bus_addr{0}, 0x100).has_value());
  // The identity, as on a PC.
  CHECK(win::identity().translate(vtr::bus_addr{0xfebf'0000}, 0x1000) ==
        vtr::phys_addr{0xfebf'0000});
}

TEST_CASE("core: intrusive list order and erase") {
  item a{1}, b{2}, c{3};
  vtr::intrusive_list<item> l;
  l.push_back(a);
  l.push_back(b);
  l.push_front(c);
  CHECK_EQ(l.size(), 3u);
  CHECK_EQ(l.front().v, 3);
  vtr::intrusive_list<item>::erase(a);
  CHECK(!a.linked());
  CHECK_EQ(l.pop_front()->v, 3);
  CHECK_EQ(l.pop_front()->v, 2);
  CHECK(l.empty());
}

TEST_CASE("core: intrusive queue fifo") {
  item a{1}, b{2};
  vtr::intrusive_queue<item> q;
  q.push(a);
  q.push(b);
  auto t = q.take();
  CHECK(q.empty());
  CHECK_EQ(t.pop()->v, 1);
  CHECK_EQ(t.pop()->v, 2);
  CHECK(t.pop() == nullptr);
}

TEST_CASE("core: intrusive queue knows its members and removes any of them") {
  item a{1}, b{2}, c{3}, d{4};
  vtr::intrusive_queue<item> q;
  CHECK(!a.queued());
  q.push(a);
  CHECK(a.queued()); // also as the last element
  q.push(b);
  q.push(c);
  CHECK(q.remove(b)); // middle
  CHECK(!b.queued());
  CHECK(!q.remove(b));
  CHECK(!q.remove(d)); // never queued
  CHECK(q.remove(c));  // the tail: pushes still append after a
  q.push(d);
  CHECK(q.remove(a)); // the head
  CHECK_EQ(q.pop()->v, 4);
  CHECK(q.empty());
  CHECK(!d.queued());
}

namespace {
volatile int none_yet = 0;
struct in_an_assertion {};
struct in_a_source_location {};
template <class Named>
struct members {
  static constexpr unsigned line = __LINE__ + 1;
  [[gnu::noinline]] static void asserts(int n) { VTR_ASSERT(n != 0); }
  [[gnu::noinline]] static const char* own_name() {
    return std::source_location::current().function_name();
  }
};
constexpr unsigned inline_line = __LINE__ + 1;
inline void panics_inline() { vtr::panic("inline"); }
int takes(int n = (vtr::panic("no number"), 1)) { return n; }

// The line on stderr for this message at this line of this file.
std::string panic_line(const char* message, unsigned line) {
#ifdef _WIN32
  constexpr const char* end = "\r\n";
#else
  constexpr const char* end = "\n";
#endif
  return std::string("vtr panic: ") + message + " (" + __FILE__ + ":" + std::to_string(line) + ")" +
         end;
}
} // namespace

TEST_CASE("core: a panic prints its message, and the file and line of whoever panics") {
  using vtr::testing::panics_with;
  // All before the first check, as a child on Windows runs what comes before it again.
  constexpr unsigned first = __LINE__ + 1;
  const std::string asserted = panics_with([] { VTR_ASSERT(none_yet != 0); }).second;
  const std::string direct = panics_with([] { vtr::panic("direct"); }).second;
  const std::string by_default = panics_with([] { (void)takes(); }).second;
  const std::string member =
      panics_with([] { members<in_an_assertion>::asserts(none_yet); }).second;
  const std::string by_inline = panics_with([] { panics_inline(); }).second;
  CHECK_EQ(asserted, panic_line("assertion failed: none_yet != 0", first));
  CHECK_EQ(direct, panic_line("direct", first + 1));
  CHECK_EQ(by_default, panic_line("no number", first + 2)); // evaluated where the call stands
  CHECK_EQ(member, panic_line("assertion failed: n != 0", members<in_an_assertion>::line));
  CHECK_EQ(by_inline, panic_line("inline", inline_line));
}

#ifdef __linux__
TEST_CASE("core: a program holds no name of a function for its assertions") {
  members<in_an_assertion>::asserts(1);
  const std::string other = members<in_a_source_location>::own_name(); // "... [Named = ...]"
  std::ifstream own("/proc/self/exe", std::ios::binary);
  const std::string program((std::istreambuf_iterator<char>(own)), {});
  CHECK(program.contains(other)); // so a name would be found
  const std::size_t from = other.rfind("Named"), at = other.rfind("in_a_source_location");
  REQUIRE(from < at);
  CHECK(!program.contains(other.substr(from, at - from) + "in_an" + "_assertion"));
}
#endif

#ifdef _WIN32
TEST_CASE("core: a panic asks its hook whether to print, and aborts either way") {
  using vtr::testing::panics_with;
  const auto [plain, plain_text] = panics_with([] { vtr::panic("no hook"); });
  CHECK(plain);
  CHECK(plain_text.contains("vtr panic: no hook ("));
  const auto [printed, printed_text] = panics_with([] {
    vtr::panic_hook = [](const char*, const char*, unsigned) noexcept { return true; };
    vtr::panic("last words");
  });
  CHECK(printed);
  CHECK(printed_text.contains("vtr panic: last words ("));
  const auto [silent, silent_text] = panics_with([] {
    vtr::panic_hook = [](const char* message, const char* file, unsigned line) noexcept {
      std::fprintf(stderr, "hook: %s %d %d\n", message, file[0] != '\0', line != 0);
      return false;
    };
    vtr::panic("last words");
  });
  CHECK(silent);
  CHECK_EQ(silent_text, std::string("hook: last words 1 1\r\n"));
}
#endif

TEST_CASE("core: the harness ends a child that runs past its limit, and it does not hold") {
  CHECK(vtr::testing::holds_in_child([] { return true; }, 20));
  CHECK(!vtr::testing::holds_in_child(
      [] {
        const std::time_t start = std::time(nullptr);
        while (std::time(nullptr) - start < 5) { // bounded, should the limit not work
        }
        return true;
      },
      1));
}

TEST_CASE("core: pushing an element already in a queue panics") {
  CHECK(vtr::testing::panics([] {
    item a{1}, b{2};
    vtr::intrusive_queue<item> q;
    q.push(a);
    q.push(b);
    q.push(a); // would make b's link point back at a: a cycle, and b lost on pop
    vtr::testing::exit_child(0);
  }));
}

namespace {
constexpr std::array<std::byte, 9> one_to_nine() {
  std::array<std::byte, 9> bytes{};
  for (std::size_t i = 0; i < bytes.size(); ++i)
    bytes[i] = static_cast<std::byte>(i + 1);
  return bytes;
}
// Whether `use(bytes, at)` panics when the last of its `width` bytes would be the first past
// the end, and at the largest place there is, and not at the last place inside.
template <class Use>
bool ends_with_the_bytes(std::size_t width, Use use) {
  auto bytes = one_to_nine();
  use(std::span(bytes), bytes.size() - width);
  const auto refused = [&](std::size_t at) {
    return vtr::testing::panics([&] {
      use(std::span(bytes), at);
      vtr::testing::exit_child(0);
    });
  };
  return refused(bytes.size() - width + 1) && refused(~std::size_t{0});
}
} // namespace

// So do the forms with a place, at a place that is not aligned.
static_assert([] {
  constexpr auto b = one_to_nine();
  return vtr::load_be16(b, 1) == 0x0203 && vtr::load_be32(b, 1) == 0x02030405u &&
         vtr::load_be64(b, 1) == 0x0203040506070809ull && vtr::load_le16(b, 1) == 0x0302 &&
         vtr::load_le32(b, 1) == 0x05040302u && vtr::load_le64(b, 1) == 0x0908070605040302ull;
}());

TEST_CASE("core: a load or store at a place that is not wholly inside the bytes panics") {
  using bytes = std::span<std::byte>;
  CHECK(ends_with_the_bytes(2, [](bytes b, std::size_t at) { (void)vtr::load_be16(b, at); }));
  CHECK(ends_with_the_bytes(4, [](bytes b, std::size_t at) { (void)vtr::load_be32(b, at); }));
  CHECK(ends_with_the_bytes(8, [](bytes b, std::size_t at) { (void)vtr::load_be64(b, at); }));
  CHECK(ends_with_the_bytes(2, [](bytes b, std::size_t at) { (void)vtr::load_le16(b, at); }));
  CHECK(ends_with_the_bytes(4, [](bytes b, std::size_t at) { (void)vtr::load_le32(b, at); }));
  CHECK(ends_with_the_bytes(8, [](bytes b, std::size_t at) { (void)vtr::load_le64(b, at); }));
  CHECK(ends_with_the_bytes(2, [](bytes b, std::size_t at) { vtr::store_be16(b, at, 1); }));
  CHECK(ends_with_the_bytes(4, [](bytes b, std::size_t at) { vtr::store_be32(b, at, 1); }));
  CHECK(ends_with_the_bytes(8, [](bytes b, std::size_t at) { vtr::store_be64(b, at, 1); }));
  CHECK(ends_with_the_bytes(2, [](bytes b, std::size_t at) { vtr::store_le16(b, at, 1); }));
  CHECK(ends_with_the_bytes(4, [](bytes b, std::size_t at) { vtr::store_le32(b, at, 1); }));
  CHECK(ends_with_the_bytes(8, [](bytes b, std::size_t at) { vtr::store_le64(b, at, 1); }));
  const std::span<const std::byte> nothing;
  CHECK(vtr::testing::panics([&] {
    (void)vtr::load_be16(nothing, 0);
    vtr::testing::exit_child(0);
  }));
}

TEST_CASE("core: a store at a place writes its own bytes, in order, and no other") {
  const auto after = [](auto store) {
    std::array<std::byte, 10> b{};
    store(b);
    std::uint64_t digits = 0; // each byte is below 10
    for (const std::byte one : b)
      digits = digits * 10 + std::to_integer<std::uint64_t>(one);
    return digits;
  };
  CHECK_EQ(after([](auto& b) { vtr::store_be16(b, 1, 0x0102); }), 120'000'000u);
  CHECK_EQ(after([](auto& b) { vtr::store_be32(b, 1, 0x01020304); }), 123'400'000u);
  CHECK_EQ(after([](auto& b) { vtr::store_be64(b, 1, 0x0102030405060708); }), 123'456'780u);
  CHECK_EQ(after([](auto& b) { vtr::store_le16(b, 1, 0x0102); }), 210'000'000u);
  CHECK_EQ(after([](auto& b) { vtr::store_le32(b, 1, 0x01020304); }), 432'100'000u);
  CHECK_EQ(after([](auto& b) { vtr::store_le64(b, 1, 0x0102030405060708); }), 876'543'210u);
}

// The byte-order helpers run at compile time.
static_assert([] {
  std::byte b[8]{};
  vtr::store_be32(b, 0x01020304u);
  vtr::store_le32(b + 4, 0x01020304u);
  return vtr::load_be32(b) == 0x01020304u && vtr::load_le32(b + 4) == 0x01020304u &&
         vtr::load_be16(b) == 0x0102 && vtr::load_le16(b + 4) == 0x0304 &&
         vtr::load_le64(b) == 0x0102030404030201ull;
}());

TEST_CASE("core: byte order") {
  std::byte b[8]{};
  vtr::store_be32(b, 0x01020304u);
  CHECK_EQ(std::to_integer<int>(b[0]), 1);
  CHECK_EQ(vtr::load_be32(b), 0x01020304u);
  vtr::store_be16(b, 0xabcd);
  CHECK_EQ(vtr::load_be16(b), 0xabcd);
  vtr::store_le64(b, 0x1122334455667788ull);
  CHECK(vtr::load_le64(b) == 0x1122334455667788ull);
  CHECK_EQ(std::to_integer<int>(b[0]), 0x88);
  vtr::store_le32(b, 0x01020304u);
  CHECK_EQ(std::to_integer<int>(b[0]), 4);
  CHECK_EQ(vtr::load_le32(b), 0x01020304u);
  vtr::store_le16(b, 0xabcd);
  CHECK_EQ(std::to_integer<int>(b[0]), 0xcd);
  CHECK_EQ(vtr::load_le16(b), 0xabcd);
}

TEST_CASE("core: CRC-32 of the usual test text, whole and in pieces, and of nothing") {
  const char text[] = "123456789";
  const auto bytes = std::as_bytes(std::span(text, 9));
  CHECK_EQ(vtr::crc32(bytes), 0xcbf43926u);
  for (std::size_t cut = 0; cut <= 9; ++cut) {
    const std::uint32_t first = vtr::crc32_update(vtr::crc32_init, bytes.first(cut));
    CHECK_EQ(vtr::crc32_final(vtr::crc32_update(first, bytes.subspan(cut))), 0xcbf43926u);
  }
  CHECK_EQ(vtr::crc32({}), 0u);
}

TEST_CASE("core: upcase has every letter of the table that exFAT recommends") {
  CHECK_EQ(vtr::upcase(u'a'), u'A');
  CHECK_EQ(vtr::upcase(u'é'), u'É');
  CHECK_EQ(vtr::upcase(u'ß'), u'ß');
  // The checksum of the specification (7.2.2), over the table as it prints it: a value for each
  // unit, but 0xFFFF and a count for four stretches that are their own capitals.
  std::uint32_t sum = 0;
  unsigned bytes = 0;
  const auto add = [&](unsigned value) {
    for (const unsigned b : {value & 0xff, value >> 8}) {
      sum = ((sum & 1) << 31) + (sum >> 1) + b;
      ++bytes;
    }
  };
  for (std::uint32_t c = 0; c < 0xffff; ++c) {
    const unsigned alone = c == 0x0587 ? 6134 : c == 0x2185 ? 843 : c == 0x24ea ? 1862 : 0;
    const unsigned skipped = c == 0x2d26 ? 53787 : alone;
    if (skipped == 0) {
      add(vtr::upcase(static_cast<char16_t>(c)));
      continue;
    }
    for (std::uint32_t own = c; own < c + skipped; ++own)
      CHECK_EQ(vtr::upcase(static_cast<char16_t>(own)), static_cast<char16_t>(own));
    add(0xffff);
    add(skipped);
    c += skipped - 1;
  }
  add(vtr::upcase(u'\xffff'));
  CHECK_EQ(bytes, 5836u);
  CHECK_EQ(sum, 0xe619d30du);
}

TEST_CASE("core: a UTF-8 text is read as UTF-16, and stops for good where it is malformed") {
  const auto read = [](std::string_view text, bool& bad) {
    vtr::utf16_reader from(text);
    std::u16string units;
    for (char16_t unit = 0; from.next(unit);)
      units += unit;
    bad = from.bad();
    char16_t more = u'-';
    CHECK(!from.next(more));
    CHECK_EQ(more, u'-');
    return units;
  };
  bool bad = false;
  // The first and the last character of each length, and those beside the surrogates.
  CHECK(read("a\x7f\xc2\x80\xdf\xbf\xe0\xa0\x80\xef\xbf\xbf\xed\x9f\xbf\xee\x80\x80", bad) ==
        u"a\x7f\x80\x7ff\x800\xffff\xd7ff\xe000");
  CHECK(!bad);
  const std::u16string wide = read("\xf0\x90\x80\x80\xf4\x8f\xbf\xbf", bad);
  CHECK(!bad);
  REQUIRE(wide.size() == 4);
  CHECK_EQ(unsigned{wide[0]}, 0xd800u);
  CHECK_EQ(unsigned{wide[1]}, 0xdc00u);
  CHECK_EQ(unsigned{wide[2]}, 0xdbffu);
  CHECK_EQ(unsigned{wide[3]}, 0xdfffu);
  CHECK(read("", bad).empty());
  CHECK(!bad);
  const std::string_view malformed[] = {
      "\xc1\xbf",         // overlong, of two bytes
      "\xe0\x9f\xbf",     // of three
      "\xf0\x8f\xbf\xbf", // of four
      "\xed\xa0\x80",     // the first surrogate
      "\xed\xbf\xbf",     // the last
      "\xf4\x90\x80\x80", // past U+10FFFF
      "\x80",             // no first byte
      "\xf8\x88\x80\x80", // nor this
      "\xe2\x82",         // cut off
      "\xe2\x82z",        // or gone on with something else
  };
  for (const std::string_view text : malformed) {
    CHECK(read("ab" + std::string(text) + "c", bad) == u"ab");
    CHECK(bad);
    CHECK_EQ(vtr::utf16_size("ab" + std::string(text)), 0u);
  }
  CHECK_EQ(vtr::utf16_size("a\xf0\x9f\x98\x80"), 3u);
  // Nothing behind the text is read, though it would complete the character.
  CHECK_EQ(vtr::utf16_size(std::string_view("\xe2\x82\xac", 2)), 0u);
}

TEST_CASE("core: byte range overlap handles empty adjacent symmetric and top address ranges") {
  std::byte bytes[16]{};
  CHECK(!vtr::memory_overlaps(nullptr, 0, bytes, 16));
  CHECK(!vtr::memory_overlaps(bytes, 16, nullptr, 0));
  CHECK(!vtr::memory_overlaps(bytes, 8, bytes + 8, 8));
  CHECK(vtr::memory_overlaps(bytes, 9, bytes + 8, 8));
  CHECK(vtr::memory_overlaps(bytes + 8, 8, bytes, 9));
  CHECK(vtr::memory_overlaps(bytes, 16, bytes, 1));
  const auto top = ~std::uintptr_t{0};
  const auto a = reinterpret_cast<const void*>(top - 3), b = reinterpret_cast<const void*>(top);
  CHECK(vtr::memory_overlaps(a, 4, b, 1));
  CHECK(!vtr::memory_overlaps(a, 3, b, 1));
  CHECK(vtr::memory_overlaps(b, 1, a, 4));
}
