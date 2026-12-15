// The DER writer (X.690 section 10): each element type in its distinguished form, the
// length forms at every boundary, the RFC 5280 time forms, and out_of_space at each kind
// of write; everything written reads back through der::reader.
#include <cstdint>
#include <initializer_list>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/x509/der.hpp>
#include <vtr/x509/der_writer.hpp>

using namespace vtr::x509;

namespace {

std::vector<std::byte> b(std::initializer_list<int> v) {
  std::vector<std::byte> out;
  for (int x : v)
    out.push_back(static_cast<std::byte>(x));
  return out;
}

bool same(der::bytes a, const std::vector<std::byte>& e) { return der::equal(a, e); }

// The bytes `write` puts into a writer over a large buffer.
template <class F>
std::vector<std::byte> written(F&& write) {
  std::vector<std::byte> buf(1 << 17);
  der::writer w(buf);
  write(w);
  return {w.written().begin(), w.written().end()};
}

// An OCTET STRING of `n` octets, through element() or open()/close().
std::vector<std::byte> octets_of(std::size_t n, bool constructed) {
  std::vector<std::byte> content(n, std::byte{0x5a});
  return written([&](der::writer& w) {
    if (!constructed) {
      w.octets(content);
      return;
    }
    const auto m = w.open(der::tag::sequence);
    w.encoded(content);
    w.close(m);
  });
}

// The octets before the content: the tag and the length.
std::vector<std::byte> header_of(const std::vector<std::byte>& e, std::size_t content) {
  return {e.begin(), e.end() - static_cast<std::ptrdiff_t>(content)};
}

std::string_view text_of(const std::vector<std::byte>& e) {
  return {reinterpret_cast<const char*>(e.data()) + 2, e.size() - 2};
}

// The kind and code a write over `room` octets throws, through a volatile pointer so the
// catch is not proven dead.
enum class thrown { none, out_of_space, invalid_argument, other };
using write_fn = void (*)(der::writer&);
thrown throws_in(std::size_t room, write_fn f) {
  std::vector<std::byte> buf(room);
  der::writer w(buf);
  volatile write_fn call = f;
  try {
    call(w);
  } catch (const vtr::out_of_space& e) {
    return e.code() == vtr::errc::no_space ? thrown::out_of_space : thrown::other;
  } catch (const vtr::invalid_argument& e) {
    return e.code() == vtr::errc::invalid_argument ? thrown::invalid_argument : thrown::other;
  } catch (...) {
    return thrown::other;
  }
  return thrown::none;
}

} // namespace

TEST_CASE("der writer: lengths take the fewest octets at every boundary") {
  const std::pair<std::size_t, std::vector<std::byte>> cases[] = {
      {0, b({0x04, 0x00})},
      {127, b({0x04, 0x7f})},
      {128, b({0x04, 0x81, 0x80})},
      {255, b({0x04, 0x81, 0xff})},
      {256, b({0x04, 0x82, 0x01, 0x00})},
      {65535, b({0x04, 0x82, 0xff, 0xff})},
      {65536, b({0x04, 0x83, 0x01, 0x00, 0x00})},
  };
  for (const auto& [n, header] : cases) {
    const auto e = octets_of(n, false);
    CHECK(same(header_of(e, n), header));
    auto r = der::reader{e}.octets();
    REQUIRE(r.has_value());
    CHECK_EQ(r->size(), n);
  }
}

TEST_CASE("der writer: close backpatches the fewest length octets and moves the content") {
  for (const std::size_t n : {std::size_t{0}, std::size_t{127}, std::size_t{128}, std::size_t{255},
                              std::size_t{256}, std::size_t{65535}, std::size_t{65536}}) {
    const auto e = octets_of(n, true);
    auto header = octets_of(n, false);
    header[0] = std::byte{der::tag::sequence};
    CHECK(same(e, header)); // the same octets as the one-shot form, content in place
    der::reader r{e};
    auto s = r.read(der::tag::sequence);
    REQUIRE(s.has_value());
    CHECK_EQ(s->content.size(), n);
    CHECK(r.finish().has_value());
  }
}

TEST_CASE("der writer: nested elements close innermost first") {
  const auto e = written([](der::writer& w) {
    const auto outer = w.open(der::tag::sequence);
    const auto inner = w.open(der::tag::set);
    w.null();
    w.close(inner);
    std::vector<std::byte> big(200, std::byte{1});
    w.octets(big);
    w.close(outer);
  });
  der::reader r{e};
  auto outer = r.enter(der::tag::sequence);
  REQUIRE(outer.has_value());
  auto inner = outer->enter(der::tag::set);
  REQUIRE(inner.has_value());
  CHECK(inner->null().has_value());
  CHECK(inner->finish().has_value());
  auto big = outer->octets();
  REQUIRE(big.has_value());
  CHECK_EQ(big->size(), 200u);
  CHECK(outer->finish().has_value());
  CHECK(r.finish().has_value());
}

TEST_CASE("der writer: integers are minimal, with a zero octet before a set top bit") {
  CHECK(same(written([](der::writer& w) { w.unsigned_integer(b({0x00, 0x00, 0x7f})); }),
             b({0x02, 0x01, 0x7f})));
  CHECK(same(written([](der::writer& w) { w.unsigned_integer(b({0x80})); }),
             b({0x02, 0x02, 0x00, 0x80})));
  CHECK(same(written([](der::writer& w) { w.unsigned_integer(b({0x00, 0xff, 0x01})); }),
             b({0x02, 0x03, 0x00, 0xff, 0x01})));
  CHECK(same(written([](der::writer& w) { w.unsigned_integer({}); }), b({0x02, 0x01, 0x00})));
  CHECK(
      same(written([](der::writer& w) { w.unsigned_integer(b({0, 0})); }), b({0x02, 0x01, 0x00})));
  CHECK(same(written([](der::writer& w) { w.integer(0); }), b({0x02, 0x01, 0x00})));
  CHECK(same(written([](der::writer& w) { w.integer(2); }), b({0x02, 0x01, 0x02})));
  CHECK(
      same(written([](der::writer& w) { w.integer(0x8000); }), b({0x02, 0x03, 0x00, 0x80, 0x00})));
  const auto max = written([](der::writer& w) { w.integer(UINT64_MAX); });
  auto v = der::reader{max}.integer();
  REQUIRE(v.has_value()); // the reader refuses a non-minimal INTEGER
  CHECK_EQ(der::to_u64(*v).value_or(0), UINT64_MAX);
}

TEST_CASE("der writer: booleans, null, OIDs, bit strings and encoded elements") {
  CHECK(same(written([](der::writer& w) { w.boolean(true); }), b({0x01, 0x01, 0xff})));
  CHECK(same(written([](der::writer& w) { w.boolean(false); }), b({0x01, 0x01, 0x00})));
  CHECK(same(written([](der::writer& w) { w.null(); }), b({0x05, 0x00})));
  CHECK(same(written([](der::writer& w) { w.oid(b({0x55, 0x1d, 0x13})); }),
             b({0x06, 0x03, 0x55, 0x1d, 0x13})));
  CHECK(same(written([](der::writer& w) { w.bits(b({0x80}), 7); }), b({0x03, 0x02, 0x07, 0x80})));
  CHECK(same(written([](der::writer& w) { w.bits({}); }), b({0x03, 0x01, 0x00})));
  CHECK(same(written([](der::writer& w) { w.encoded(b({0x05, 0x00, 0x05, 0x00})); }),
             b({0x05, 0x00, 0x05, 0x00})));
  CHECK(same(written([](der::writer& w) { w.element(der::tag::context(2), b({'a'})); }),
             b({0x82, 0x01, 'a'})));
}

TEST_CASE("der writer: UTCTime from 1950 to 2049, GeneralizedTime outside") {
  const auto at = [](std::int64_t y, unsigned m, unsigned d, int hh, int mm, int ss) {
    return der::days_from_civil(y, m, d) * 86400 + hh * 3600 + mm * 60 + ss;
  };
  const struct {
    der::seconds t;
    std::uint8_t tag;
    std::string_view text;
  } cases[] = {
      {at(1949, 12, 31, 23, 59, 59), der::tag::generalized_time, "19491231235959Z"},
      {at(1950, 1, 1, 0, 0, 0), der::tag::utc_time, "500101000000Z"},
      {at(1970, 1, 1, 0, 0, 0), der::tag::utc_time, "700101000000Z"},
      {at(2026, 1, 1, 0, 0, 0), der::tag::utc_time, "260101000000Z"},
      {at(2049, 12, 31, 23, 59, 59), der::tag::utc_time, "491231235959Z"},
      {at(2050, 1, 1, 0, 0, 0), der::tag::generalized_time, "20500101000000Z"},
      {at(2400, 2, 29, 12, 34, 56), der::tag::generalized_time, "24000229123456Z"},
      {at(9999, 12, 31, 23, 59, 59), der::tag::generalized_time, "99991231235959Z"},
      {at(0, 1, 1, 0, 0, 0), der::tag::generalized_time, "00000101000000Z"},
      {at(1, 3, 1, 1, 2, 3), der::tag::generalized_time, "00010301010203Z"},
  };
  for (const auto& c : cases) {
    const auto e = written([&](der::writer& w) { w.time(c.t); });
    REQUIRE(e.size() > 2);
    CHECK_EQ(static_cast<int>(e[0]), static_cast<int>(c.tag));
    CHECK_EQ(text_of(e), c.text);
    auto back = der::reader{e}.time();
    REQUIRE(back.has_value());
    CHECK_EQ(*back, c.t);
  }
}

TEST_CASE("der writer: a time outside years 0 to 9999 is invalid_argument") {
  CHECK_EQ(throws_in(64, [](der::writer& w) { w.time(der::days_from_civil(10000, 1, 1) * 86400); }),
           thrown::invalid_argument);
  CHECK_EQ(throws_in(64, [](der::writer& w) { w.time(der::days_from_civil(0, 1, 1) * 86400 - 1); }),
           thrown::invalid_argument);
  CHECK_EQ(
      throws_in(64, [](der::writer& w) { w.time(der::days_from_civil(10000, 1, 1) * 86400 - 1); }),
      thrown::none);
}

TEST_CASE("der writer: every kind of write past the buffer throws out_of_space") {
  const std::pair<std::size_t, write_fn> fits[] = {
      {2, [](der::writer& w) { (void)w.open(der::tag::sequence); }},
      {3, [](der::writer& w) { w.element(der::tag::octet_string, b({1})); }},
      {3, [](der::writer& w) { w.unsigned_integer(b({1})); }},
      {4, [](der::writer& w) { w.unsigned_integer(b({0x80})); }},
      {3, [](der::writer& w) { w.integer(1); }},
      {3, [](der::writer& w) { w.boolean(true); }},
      {2, [](der::writer& w) { w.null(); }},
      {3, [](der::writer& w) { w.oid(b({0x2a})); }},
      {4, [](der::writer& w) { w.bits(b({0x80}), 7); }},
      {3, [](der::writer& w) { w.octets(b({1})); }},
      {15, [](der::writer& w) { w.time(0); }},
      {17, [](der::writer& w) { w.time(der::days_from_civil(2050, 1, 1) * 86400); }},
      {2, [](der::writer& w) { w.encoded(b({5, 0})); }},
      {2, [](der::writer& w) { w.advance(2); }},
      // A long form needs one more octet at close than open reserved.
      {131,
       [](der::writer& w) {
         const auto m = w.open(der::tag::sequence);
         w.advance(128);
         w.close(m);
       }},
  };
  for (const auto& [room, f] : fits) {
    CHECK_EQ(throws_in(room, f), thrown::none);
    CHECK_EQ(throws_in(room - 1, f), thrown::out_of_space);
  }
}

TEST_CASE("der writer: a throw leaves what was written before it") {
  std::vector<std::byte> buf(3);
  der::writer w(buf);
  w.null();
  bool threw = false;
  try {
    w.null();
  } catch (const vtr::out_of_space&) {
    threw = true;
  }
  CHECK(threw);
  CHECK(same(w.written(), b({0x05, 0x00})));
}
