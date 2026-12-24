// Framing: sentences found in a byte stream split anywhere, every way a line can be
// malformed, the length limit, and recovery afterwards.
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <vtr/nmea/framer.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::nmea;

namespace {
// Dale DePriest's NMEA reference page (gpsinformation.org), used as data.
constexpr std::string_view gga_line =
    "$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47\r\n";
constexpr std::string_view rmc_line =
    "$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*6A\r\n";

struct collected {
  std::vector<std::string> bodies;
  std::vector<reject> rejects;
};

// Feeds `in` in pieces of at most `chunk` bytes and records what comes out.
template <std::size_t N = standard_max_length>
collected run(basic_framer<N>& f, std::string_view in, std::size_t chunk = SIZE_MAX) {
  collected c;
  while (!in.empty()) {
    std::string_view piece = in.substr(0, chunk);
    in.remove_prefix(piece.size());
    while (!piece.empty()) {
      const feed_result r = f.feed(piece);
      if (r.consumed == 0 || r.consumed > piece.size()) {
        c.bodies.emplace_back("<consumed out of range>");
        return c;
      }
      piece.remove_prefix(r.consumed);
      if (r.what == event::sentence)
        c.bodies.emplace_back(f.current().body);
      else if (r.what == event::rejected)
        c.rejects.push_back(r.why);
    }
  }
  return c;
}

template <std::size_t N = standard_max_length>
collected run(std::string_view in, framer_config cfg = {}) {
  basic_framer<N> f(cfg);
  return run(f, in);
}

std::string with_checksum(std::string_view body_with_start) {
  static constexpr char hex[] = "0123456789ABCDEF";
  const std::uint8_t c = checksum(body_with_start.substr(1));
  std::string s(body_with_start);
  s += '*';
  s += hex[c >> 4];
  s += hex[c & 15];
  return s;
}
} // namespace

TEST_CASE("framer: a sentence with CR LF is accepted, its body without delimiters") {
  framer f;
  const auto c = run(f, gga_line);
  REQUIRE(c.bodies.size() == 1);
  CHECK_EQ(c.bodies[0], std::string(gga_line.substr(1, gga_line.size() - 6)));
  CHECK(c.rejects.empty());
  CHECK_EQ(f.counters().sentences, 1u);
  CHECK_EQ(f.counters().bare_terminators, 0u);
  CHECK_EQ(f.counters().garbage_bytes, 0u);
  CHECK(f.current().has_checksum);
  CHECK_EQ(f.current().start, '$');
}

TEST_CASE("framer: the same sentences come out however the stream is split") {
  const std::string stream = std::string("junk\r\n") + std::string(gga_line) + "\x01\x02" +
                             std::string(rmc_line) + "$GPGGA,1*00\r\n" + std::string(gga_line);
  framer whole;
  const auto ref = run(whole, stream);
  REQUIRE(ref.bodies.size() == 3);
  REQUIRE(ref.rejects.size() == 1);
  for (std::size_t split = 0; split <= stream.size(); ++split) {
    framer f;
    collected c = run(f, std::string_view(stream).substr(0, split));
    const collected d = run(f, std::string_view(stream).substr(split));
    c.bodies.insert(c.bodies.end(), d.bodies.begin(), d.bodies.end());
    c.rejects.insert(c.rejects.end(), d.rejects.begin(), d.rejects.end());
    CHECK(c.bodies == ref.bodies);
    CHECK(c.rejects == ref.rejects);
    CHECK_EQ(f.counters().garbage_bytes, whole.counters().garbage_bytes);
  }
  for (std::size_t chunk = 1; chunk <= 7; ++chunk) {
    framer f;
    const auto c = run(f, stream, chunk);
    CHECK(c.bodies == ref.bodies);
    CHECK(c.rejects == ref.rejects);
  }
}

TEST_CASE("framer: a lower-case checksum is accepted") {
  const auto c = run("$GPXTE,A,A,0.67,L,N*6f\r\n");
  CHECK_EQ(c.bodies.size(), 1u);
}

TEST_CASE("framer: a wrong checksum is rejected and counted; the next sentence is accepted") {
  framer f;
  const auto c =
      run(f, std::string("$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*48\r\n") +
                 std::string(rmc_line));
  REQUIRE(c.rejects.size() == 1);
  CHECK(c.rejects[0] == reject::checksum_mismatch);
  CHECK_EQ(c.bodies.size(), 1u);
  CHECK_EQ(f.counters().checksum_mismatch, 1u);
  CHECK_EQ(f.counters().rejected(), 1u);
}

TEST_CASE("framer: a checksum not exactly two hex digits before the line end is rejected") {
  for (std::string_view bad : {"$GPRMC,,V,,,,,,,,,,N*532\r\n", "$GPRMC,,V,,,,,,,,,,N*5\r\n",
                               "$GPRMC,,V,,,,,,,,,,N*\r\n", "$GPRMC,,V,,,,,,,,,,N*5g\r\n",
                               "$GPRMC,,V,,,,,,,,,,N* 53\r\n", "$GPRMC,,V,,,,,,,,,,N*53 \r\n"}) {
    framer f;
    const auto c = run(f, std::string(bad) + std::string(gga_line));
    REQUIRE(c.rejects.size() == 1);
    CHECK(c.rejects[0] == reject::bad_checksum);
    CHECK_EQ(c.bodies.size(), 1u); // the GGA after it
    CHECK_EQ(f.counters().bad_checksum, 1u);
  }
  // The well-formed form of the same sentence is accepted.
  CHECK_EQ(run("$GPRMC,,V,,,,,,,,,,N*53\r\n").bodies.size(), 1u);
}

TEST_CASE("framer: a sentence without a checksum is rejected unless allowed") {
  const std::string_view line = "$GPGLL,4916.45,N,12311.12,W,225444,A\r\n";
  framer strict;
  const auto c = run(strict, line);
  REQUIRE(c.rejects.size() == 1);
  CHECK(c.rejects[0] == reject::missing_checksum);
  CHECK_EQ(strict.counters().missing_checksum, 1u);

  framer lax(framer_config{.require_checksum = false});
  const auto d = run(lax, line);
  REQUIRE(d.bodies.size() == 1);
  CHECK_EQ(d.bodies[0], std::string("GPGLL,4916.45,N,12311.12,W,225444,A"));
  CHECK(!lax.current().has_checksum);
  CHECK_EQ(lax.counters().unchecked, 1u);
  // A sentence that has one is still checked when checksums are optional.
  const auto e =
      run(std::string("$GPXTE,A,A,0.67,L,N*6E\r\n"), framer_config{.require_checksum = false});
  CHECK_EQ(e.bodies.size(), 0u);
}

TEST_CASE("framer: LF alone or CR alone ends a sentence, and is counted") {
  framer f;
  const auto c =
      run(f, "$GPRMC,,V,,,,,,,,,,N*53\n$GPRMC,,V,,,,,,,,,,N*53\r$GPRMC,,V,,,,,,,,,,N*53\r\n");
  CHECK_EQ(c.bodies.size(), 3u);
  CHECK_EQ(f.counters().bare_terminators, 2u);
  // Blank lines and repeated terminators between sentences are not garbage.
  framer g;
  const auto d = run(g, "\r\n\r\n\n\r\r\n$GPRMC,,V,,,,,,,,,,N*53\r\n\r\n");
  CHECK_EQ(d.bodies.size(), 1u);
  CHECK_EQ(g.counters().garbage_bytes, 0u);
}

TEST_CASE(
    "framer: a CR at the end of one feed and the LF at the start of the next are one line end") {
  framer f;
  const std::string_view a = "$GPRMC,,V,,,,,,,,,,N*53\r";
  auto r = f.feed(a);
  CHECK(r.what == event::sentence);
  CHECK_EQ(r.consumed, a.size());
  r = f.feed(std::string_view("\n"));
  CHECK(r.what == event::need_more);
  CHECK_EQ(f.counters().bare_terminators, 0u);
  CHECK_EQ(f.counters().garbage_bytes, 0u);
}

TEST_CASE("framer: the 82-character limit is exact, counting CR LF") {
  // "$" + body + "*hh" = 80 characters, + CR LF = 82.
  std::string body = "$GPTXT,";
  while (body.size() < 77)
    body += 'A';
  const std::string at_limit = with_checksum(body) + "\r\n";
  CHECK_EQ(at_limit.size(), 82u);
  framer f;
  CHECK_EQ(run(f, at_limit).bodies.size(), 1u);

  const std::string over = with_checksum(body + "A") + "\r\n";
  CHECK_EQ(over.size(), 83u);
  framer g;
  const auto c = run(g, over + at_limit);
  REQUIRE(c.rejects.size() == 1);
  CHECK(c.rejects[0] == reject::too_long);
  CHECK_EQ(c.bodies.size(), 1u); // recovered at the next '$'
  CHECK_EQ(g.counters().too_long, 1u);

  // Without a checksum the same limit holds for the characters before the line end.
  std::string lax_body = "$GPTXT,";
  while (lax_body.size() < 80)
    lax_body += 'A';
  framer h(framer_config{.require_checksum = false});
  CHECK_EQ(run(h, lax_body + "\r\n").bodies.size(), 1u);
  framer k(framer_config{.require_checksum = false});
  const auto e = run(k, lax_body + "A\r\n");
  REQUIRE(e.rejects.size() == 1);
  CHECK(e.rejects[0] == reject::too_long);
}

TEST_CASE("framer: a larger limit accepts long proprietary sentences") {
  // Quectel LC29T(AA)&LC99T(IA) GNSS Protocol Specification V1.0, 2.3.8 example.
  const std::string_view ppsdata =
      "$PSTMPPSDATA,1,1,1,0,1,0,0.500000,0,350,305,357,841,0,0,0,10,22667,32,3,15,18,0,0,0,"
      "5.191e-09,65473971.84,26000005.36,4*24\r\n";
  CHECK(ppsdata.size() > standard_max_length);
  framer standard;
  const auto c = run(standard, ppsdata);
  REQUIRE(c.rejects.size() == 1);
  CHECK(c.rejects[0] == reject::too_long);
  basic_framer<256> big;
  CHECK_EQ(run(big, ppsdata).bodies.size(), 1u);
}

TEST_CASE("framer: an overlong line without a delimiter is dropped up to its LF") {
  framer f;
  std::string junk = "$GPTXT,";
  junk.append(300, 'x');
  const auto c = run(f, junk + "\r\n" + std::string(gga_line));
  CHECK_EQ(c.rejects.size(), 1u);
  CHECK_EQ(c.bodies.size(), 1u);
  CHECK_EQ(f.counters().garbage_bytes, 0u); // the dropped rest is part of the rejection
}

TEST_CASE("framer: control, non-ASCII and reserved characters reject the sentence") {
  for (char bad : {'\0', '\t', '\x7f', '\xff', '\\', '~'}) {
    std::string line = "$GPTXT,ab";
    line += bad;
    line += "cd*00\r\n";
    framer f;
    const auto c = run(f, line + std::string(gga_line));
    REQUIRE(c.rejects.size() == 1);
    CHECK(c.rejects[0] == reject::bad_character);
    CHECK_EQ(c.bodies.size(), 1u);
    CHECK_EQ(f.counters().bad_character, 1u);
  }
}

TEST_CASE("framer: a start delimiter inside a sentence interrupts it; the new one is kept") {
  framer f;
  const auto c = run(f, std::string("$GPGGA,1235") + std::string(rmc_line));
  REQUIRE(c.rejects.size() == 1);
  CHECK(c.rejects[0] == reject::interrupted);
  REQUIRE(c.bodies.size() == 1);
  CHECK(c.bodies[0].starts_with("GPRMC"));
  // In the checksum too, and "$$" (an empty sentence interrupted).
  const auto d =
      run(std::string("$GPGGA,1*4") + std::string(rmc_line) + "$" + std::string(rmc_line));
  CHECK_EQ(d.rejects.size(), 2u);
  CHECK(d.rejects[0] == reject::interrupted && d.rejects[1] == reject::interrupted);
  CHECK_EQ(d.bodies.size(), 2u);
  // After '*hh' but before the line end.
  const auto e = run(std::string("$GPRMC,,V,,,,,,,,,,N*53") + std::string(rmc_line));
  REQUIRE(e.rejects.size() == 1);
  CHECK(e.rejects[0] == reject::interrupted);
  CHECK_EQ(e.bodies.size(), 1u);
}

TEST_CASE("framer: bytes outside sentences are counted as garbage and skipped") {
  framer f;
  // A text prefix (minmea's "gps: $GPGLL" trap) and binary bytes between sentences.
  const std::string stream =
      std::string("gps: ") + std::string(gga_line) + "\xb5\x62\x01\x07" + std::string(rmc_line);
  const auto c = run(f, stream);
  CHECK_EQ(c.bodies.size(), 2u);
  CHECK(c.rejects.empty());
  CHECK_EQ(f.counters().garbage_bytes, 9u);
}

TEST_CASE("framer: an encapsulation sentence starts with '!'") {
  framer f;
  // NMEA 0183 AIS encapsulation (a widely published AIVDM example), framed only.
  const auto c = run(f, "!AIVDM,1,1,,B,177KQJ5000G?tO`K>RA1wUbN0TKH,0*5C\r\n");
  REQUIRE(c.bodies.size() == 1);
  CHECK_EQ(f.current().start, '!');
}

TEST_CASE("framer: reset drops a partial sentence and keeps the counters") {
  framer f;
  (void)run(f, std::string("$GPRMC,,V,,,,,,,,,,N*53\r\n") + "$GPGGA,123");
  f.reset();
  // Without the reset the tail would be glued to the partial sentence.
  const auto c = run(f, ",A*00\r\n" + std::string(rmc_line));
  CHECK_EQ(c.bodies.size(), 1u);
  CHECK_EQ(f.counters().sentences, 2u);
  CHECK(f.current().body.starts_with("GPRMC,123519"));
}

TEST_CASE("framer: an empty sentence frames; the address check is the parser's") {
  const auto c = run("$*00\r\n");
  REQUIRE(c.bodies.size() == 1);
  CHECK(c.bodies[0].empty());
}

TEST_CASE("framer: feed_all calls back once per sentence, and the byte overloads agree") {
  framer f;
  std::size_t calls = 0;
  const std::string stream = std::string(gga_line) + "xx" + std::string(rmc_line);
  CHECK_EQ(f.feed_all(stream, [&](const sentence&) { ++calls; }), 2u);
  CHECK_EQ(calls, 2u);

  framer g;
  const auto* bytes = reinterpret_cast<const std::uint8_t*>(gga_line.data());
  const auto r = g.feed(std::span<const std::uint8_t>(bytes, gga_line.size()));
  CHECK(r.what == event::sentence);
  framer h;
  const auto r2 = h.feed(std::as_bytes(std::span<const char>(gga_line.data(), gga_line.size())));
  CHECK(r2.what == event::sentence);
  CHECK(g.current().body == h.current().body);
}

TEST_CASE("framer: current() before any sentence is empty") {
  framer f;
  CHECK(f.current().body.empty());
}

TEST_CASE("framer: checksum and hex helpers") {
  CHECK_EQ(checksum(""), 0u);
  CHECK_EQ(checksum("GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,"), 0x47u);
  CHECK_EQ(hex_value('a'), 10);
  CHECK_EQ(hex_value('F'), 15);
  CHECK_EQ(hex_value('g'), -1);
  CHECK(is_sentence_char('^'));
  CHECK(!is_sentence_char('*'));
}

TEST_CASE("framer: each reason for a rejection has a text of its own") {
  CHECK_EQ(vtr::testing::error_text_fault(reject::checksum_mismatch, reject::interrupted), "");
}
