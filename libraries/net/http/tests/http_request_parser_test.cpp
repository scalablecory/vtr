// request_parser (vtr/http/request_parser.hpp) against head_parser (fuzz/request_oracle.hpp):
// well-formed heads, a case per refusal and per order of refusals, the entries' room, and
// the parser fuzz corpus, each whole and in every split; then what only request_parser
// does: a token cut by a seam copied into the arena, adjacent pieces kept as one view,
// rebase, the copies' and entries' growth, and feeding a growing buffer.
#include "../fuzz/request_oracle.hpp"
#include <cstdio>
#include <dirent.h>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/parse/testing/check_splits.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using http::fuzzing::outcome;

namespace {

constexpr std::uint32_t default_head = 8192;
constexpr std::size_t plenty = 300 * sizeof(http::field);

void print(std::string_view what, std::string_view input) {
  std::fprintf(stderr, "  %.*s: \"", static_cast<int>(what.size()), what.data());
  for (const char c : input.substr(0, 200)) {
    if (c == '\r')
      std::fputs("\\r", stderr);
    else if (c == '\n')
      std::fputs("\\n", stderr);
    else if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) >= 0x7f)
      std::fprintf(stderr, "\\x%02x", static_cast<unsigned char>(c));
    else
      std::fputc(c, stderr);
  }
  std::fputs(input.size() > 200 ? "...\"\n" : "\"\n", stderr);
}

outcome parse_whole(std::string_view input, std::uint32_t max_head = default_head,
                    std::size_t room = plenty) {
  const std::span<const char> whole[] = {input};
  return http::fuzzing::by_request_parser(whole, max_head, room);
}

// Whether request_parser gives head_parser's outcome for `input`: whole with `room` for the
// entries; and with room for every copy as well, in every two-way split (three-way below
// `three_way_below` bytes) and one byte per buffer.
bool agrees(std::string_view input, std::uint32_t max_head = default_head,
            std::size_t room = plenty, std::size_t three_way_below = 0) {
  if (!(parse_whole(input, max_head, room) ==
        http::fuzzing::by_head_parser(input, max_head, room))) {
    print("differs whole", input);
    return false;
  }
  const std::size_t all = http::fuzzing::plenty_for(max_head);
  const outcome expected = http::fuzzing::by_head_parser(input, max_head, all);
  if (!(parse_whole(input, max_head, all) == expected)) {
    print("differs whole, with room for every copy", input);
    return false;
  }
  // Every split against the whole parse, which equals head_parser's.
  const auto bad = parse::testing::check_splits(
      input,
      [&](parse::testing::buffers b) { return http::fuzzing::by_request_parser(b, max_head, all); },
      three_way_below);
  if (bad) {
    std::fprintf(stderr, "  split at %zu, %zu:\n", bad->first, bad->second.value_or(0));
    print("differs split", input);
    return false;
  }
  std::vector<std::span<const char>> bytes;
  for (std::size_t i = 0; i < input.size(); ++i)
    bytes.emplace_back(input.data() + i, 1);
  if (!(http::fuzzing::by_request_parser(bytes, max_head, all) == expected)) {
    print("differs a byte at a time", input);
    return false;
  }
  return true;
}

} // namespace

TEST_CASE("request parser: well-formed heads parse as head_parser parses them, in every split") {
  const std::string_view heads[] = {
      "\r\nGET /a/b?q=1 HTTP/1.1\r\nHost: example\r\nX-Thing:  v a l \t\r\n"
      "Connection: keep-alive, close\r\nContent-Length: 0\r\n\r\nNEXT",
      "GET / HTTP/1.0\r\n\r\n",
      "GET http://b.example:81/x?y HTTP/1.1\r\nHost: a\r\n\r\n",
      "GET / HTTP/1.1\r\nHost: [::1]:8080\r\n\r\n",
      "GET / HTTP/1.1\r\nHost: a\r\nX-Unknown-Thing: 1\r\n\r\n",
      "GET / HTTP/1.1\r\nHost: a\r\nX: caf\xe9 \xff\r\n\r\n",
      "GET / HTTP/1.1\r\nHost: a\r\nConnection: , ,close,\r\n\r\n",
      "POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: , chunked\r\n\r\nbody",
      "GET / HTTP/1.7\r\nHost: a\r\n\r\n",
      "\r\n\r\n\r\n\r\nGET / HTTP/1.1\r\nHost: a\r\n\r\n",
      "OPTIONS * HTTP/1.1\r\nHost: a\r\n\r\n",
      "CONNECT a:443 HTTP/1.1\r\nHost: a:443\r\n\r\n",
      "POST /up HTTP/1.1\r\nHost: a\r\nContent-Length: 12\r\nExpect: 100-continue\r\n\r\n",
      "GET / HTTP/1.0\r\nConnection: keep-alive\r\nX:\r\nY: \t \r\n\r\n",
      "GET / HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\nContent-Length: 5\r\n\r\n",
      "GET / HTTP/1.1\r\nhOsT:a\r\nX-Empty:\r\n\r\n\r\n",
  };
  for (const std::string_view head : heads)
    CHECK(agrees(head, default_head, plenty, 64));
  // A browser head, and a request line of 8000 octets (RFC 9112 3).
  CHECK(agrees("GET /static/app/main.css?v=20261207 HTTP/1.1\r\nHost: vtr.local\r\n"
               "User-Agent: Mozilla/5.0 (X11; Linux x86_64; rv:140.0) Gecko/20100101\r\n"
               "Accept: text/css,*/*;q=0.1\r\nCookie: session=0123456789abcdef; theme=dark\r\n"
               "Sec-Fetch-Dest: style\r\nPriority: u=2\r\n\r\n"));
  CHECK(agrees("GET /" + std::string(7980, 'a') + " HTTP/1.1\r\nHost: a\r\n\r\n"));
  const outcome got = parse_whole(heads[0]);
  CHECK(got.result == outcome::state::complete);
  CHECK_EQ(got.head_size, heads[0].size() - 4);
  CHECK_EQ(got.fields.size(), std::size_t{4});
  CHECK_EQ(got.fields[1].second, std::string("v a l"));
}

TEST_CASE("request parser: each malformed head gets head_parser's refusal, in every split") {
  struct {
    std::string_view head;
    std::uint16_t status;
  } cases[] = {
      {"POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 4\r\nTransfer-Encoding: chunked\r\n\r\n",
       400},
      {"POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: gzip\r\n\r\n", 501},
      {"POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked, gzip\r\n\r\n", 400},
      {"POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\nTransfer-Encoding: "
       "chunked\r\n\r\n",
       400},
      {"POST / HTTP/1.0\r\nTransfer-Encoding: chunked\r\n\r\n", 400},
      {"POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 5, 6\r\n\r\n", 400},
      {"POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\nContent-Length: 6\r\n\r\n", 400},
      {"POST / HTTP/1.1\r\nHost: a\r\nContent-Length: +5\r\n\r\n", 400},
      {"POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 00000000000000000001\r\n\r\n", 400},
      {"POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 70000\r\n\r\n", 413},
      {"GET / HTTP/1.1\r\nHost: a\r\nX: a\r\n b\r\n\r\n", 400},
      {"GET / HTTP/1.1\r\nHost : a\r\n\r\n", 400},
      {"GET / HTTP/1.1\r\nHost: a\nX: b\r\n\r\n", 400},
      {"GET / HTTP/1.1\r\nHost: a\rX: b\r\n\r\n", 400},
      {"GET / HTTP/1.1\r\nX: a\r\n\r\n", 400},
      {"GET / HTTP/1.1\r\nHost: a\r\nHost: b\r\n\r\n", 400},
      {"GET / HTTP/2.0\r\nHost: a\r\n\r\n", 505},
      {"GET / HTTP/1.1 \r\nHost: a\r\n\r\n", 400},
      {"GET  / HTTP/1.1\r\nHost: a\r\n\r\n", 400},
      {"G(T / HTTP/1.1\r\nHost: a\r\n\r\n", 400},
      {"GET nopath HTTP/1.1\r\nHost: a\r\n\r\n", 400},
      {"GET /\x01 HTTP/1.1\r\nHost: a\r\n\r\n", 400},
      {"GET / HTTP/1.1\r\nHost: a\r\nExpect: 200-ok\r\n\r\n", 417},
      {"GET / HTTP/1.1\r\nHost: a\r\nX: \x7f\r\n\r\n", 400},
      {"POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: gzip, chunked\r\n\r\n", 501},
      {"GET / HTTP/1.1\r\nHost: a b\r\n\r\n", 400},
      {"GET / HTTP/1.1\r\nHost: a/b\r\n\r\n", 400},
      {"GET http://u@b/ HTTP/1.1\r\nHost: b\r\n\r\n", 400},
      {"GET http:///x HTTP/1.1\r\nHost: a\r\n\r\n", 400},
      {"CONNECT a: HTTP/1.1\r\nHost: a\r\n\r\n", 400},
      {"CONNECT a HTTP/1.1\r\nHost: a\r\n\r\n", 400},
      {"CONNECT a:99999 HTTP/1.1\r\nHost: a\r\n\r\n", 400},
      {"GET / HTTP/1.1\r\n Host: a\r\n\r\n", 400},
      {"GET a:80 HTTP/1.1\r\nHost: a\r\n\r\n", 400},
      {"GET * HTTP/1.1\r\nHost: a\r\n\r\n", 400},
      // Each reason of the request line and the field lines.
      {"\r\n\r\n\r\n\r\n\r\nGET / HTTP/1.1\r\n\r\n", 400},    // leading empty lines
      {" GET / HTTP/1.1\r\nHost: a\r\n\r\n", 400},            // malformed request line
      {"GET\r\nHost: a\r\n\r\n", 400},                        // no space in the line
      {"G\x01T / HTTP/1.1\r\nHost: a\r\n\r\n", 400},          // invalid method
      {"G\x01T\r\nHost: a b\r\n\r\n", 400},                   // malformed: the line ends first
      {"GET /a\rb HTTP/1.1\r\nHost: a\r\n\r\n", 400},         // invalid request target
      {"GET /a\r\nHost: a b\r\n\r\n", 400},                   // malformed: no second space
      {"GET / HTTP/1\r\nHost: a\r\n\r\n", 400},               // malformed version
      {"GET / HTTP/1.1x\r\nHost: a\r\n\r\n", 400},            // version too long
      {"GET / http/1.1\r\nHost: a\r\n\r\n", 400},             // version case
      {"GET / HTTP/1.1\r\nHost: a\r\n: b\r\n\r\n", 400},      // empty name
      {"GET / HTTP/1.1\r\nHost: a\r\nX\r\n\r\n", 400},        // no colon
      {"GET / HTTP/1.1\r\nHost: a\r\nX\rY: b\r\n\r\n", 400},  // CR in a name
      {"GET / HTTP/1.1\r\nHost: a\r\n\rX: b\r\n\r\n", 400},   // CR starting a line
      {"GET / HTTP/1.1\r\nHost: a\r\n\nX: b\r\n\r\n", 400},   // LF starting a line
      {"GET / HTTP/1.1\r\nHost: a\r\n\tX: b\r\n\r\n", 400},   // HTAB fold
      {"GET / HTTP/1.1\r\nHost: a\r\nX: a\x01\r\n\r\n", 400}, // control in a value
      {"GET / HTTP/0.9\r\n\r\n", 505},                        // a major version under 1
      {"GET / HTTP/1.0\r\nHost: a\r\nHost: b\r\n\r\n", 400},  // two Hosts in HTTP/1.0
  };
  for (const auto& c : cases) {
    const outcome got = parse_whole(c.head);
    CHECK(got.result == outcome::state::failed);
    if (got.status != c.status)
      print("status", c.head);
    CHECK_EQ(got.status, c.status);
    CHECK(agrees(c.head, default_head, plenty, 48));
  }
  // Size limits: a long value, 250 short fields whose entries pass the budget, an
  // incomplete head already over it, and a request line over it (414).
  std::string many = "GET / HTTP/1.1\r\nHost: a\r\n";
  for (int i = 0; i < 250; ++i)
    many += "X: y\r\n";
  const std::pair<std::string, std::uint16_t> sized[] = {
      {"GET / HTTP/1.1\r\nHost: a\r\nX: " + std::string(9000, 'a') + "\r\n\r\n", 431},
      {many + "\r\n", 431},
      {"GET / HTTP/1.1\r\nX: " + std::string(9000, 'a'), 431},
      {"GET /" + std::string(9000, 'a') + " HTTP/1.1\r\nHost: a\r\n\r\n", 414},
      {"GET /" + std::string(9000, 'a'), 414},
  };
  for (const auto& [head, status] : sized) {
    CHECK_EQ(parse_whole(head).status, status);
    CHECK(agrees(head));
  }
}

TEST_CASE("request parser: several faults give head_parser's first by its order, not by place") {
  const std::string fields = "X: y\r\nX: y\r\nX: y\r\nX: y\r\n";
  const std::string heads[] = {
      // Too large beats every error in the head, ended or not (414 when the request line
      // alone does not fit, else 431).
      "G\x01T / HTTP/1.1\r\nX: " + std::string(300, 'a') + "\r\n\r\n",
      "GET / HTTP/1.1\r\nX: \x01" + std::string(300, 'a'),
      "GET /\x01" + std::string(300, 'a') + " HTTP/1.1\r\n\r\n",
      "GET /" + std::string(300, 'a'),
      // 257 bytes, the last an undecided CR: over the budget of 256 already.
      "GET / HTTP/1.1\r\nX: " + std::string(237, 'a') + "\r",
      "\r\nGET /" + std::string(250, 'a') + " HTTP/1.1\r\n",
      // A request-line error beats the entry budget; the budget beats a field error.
      "G\x01T / HTTP/1.1\r\n" + fields + fields + fields + "\r\n",
      "GET / HTTP/1.1\r\nBad Name: 1\r\n" + fields + fields + fields + "\r\n",
      "GET / HTTP/1.1\r\nX: \x01\nX: 2\n\n\n\n\n\n\n\r\n\r\n",
      // A field error beats the checks of the whole head; the first field error wins.
      "GET / HTTP/1.1\r\nExpect: no\r\nX : 1\r\n\r\n",
      "GET / HTTP/1.1\r\nX : 1\r\nExpect: no\r\n\r\n",
      "GET / HTTP/1.1\r\nContent-Length: x\r\nHost: a\r\nHost: b\r\n\r\n",
      // A method error is "invalid method" only when a space follows in its line.
      "G\rT / HTTP/1.1\r\n\r\n",
      "G\nT/ HTTP/1.1\r\n\r\n",
      "G\x01T/\r\n \r\n\r\n",
      "GET /a\x7f/b\r\n \r\n\r\n",
  };
  for (const std::string& head : heads) {
    CHECK(parse_whole(head, 256).result != outcome::state::complete);
    CHECK(agrees(head, 256, 32 * sizeof(http::field)));
  }
}

TEST_CASE("request parser: the entries' room decides as head_parser's: none, short, exact") {
  const std::string_view good = "GET / HTTP/1.1\r\nHost: a\r\nA: 1\r\nB: 2\r\n\r\n";
  const std::string_view bad = "GET / HTTP/1.1\r\nHost: a\r\nA: \x01\r\nB: 2\r\n\r\n";
  for (std::size_t entries = 0; entries <= 4; ++entries) {
    const std::size_t room = entries * sizeof(http::field);
    CHECK(agrees(good, default_head, room));
    CHECK(agrees(bad, default_head, room));
    CHECK_EQ(parse_whole(good, default_head, room).status, entries < 3 ? 431 : 0);
    CHECK_EQ(parse_whole(bad, default_head, room).status, entries < 3 ? 431 : 400);
  }
}

TEST_CASE("request parser: the entries' budget counts a block's room not yet filled") {
  // 512 bytes after the request line: the first block takes eight entries, all the arena
  // holds. The bad field's budget check needs three, which the block already has.
  std::string bad = "GET / HTTP/1.1\r\nHost: a\r\nA: \x01\r\nB: 2\r\n\r\n";
  bad.append(512 - (bad.size() - 16), 'x');
  CHECK_EQ(parse_whole(bad, default_head, 8 * sizeof(http::field)).status, 400);
  CHECK(agrees(bad, default_head, 8 * sizeof(http::field)));
}

TEST_CASE("request parser: the parser fuzz corpus parses as head_parser parses it") {
  DIR* dir = opendir(VTR_HTTP_CORPUS);
  REQUIRE(dir != nullptr);
  std::size_t files = 0, differ = 0;
  while (const dirent* entry = readdir(dir)) {
    if (entry->d_name[0] == '.')
      continue;
    std::ifstream in(std::string(VTR_HTTP_CORPUS) + "/" + entry->d_name, std::ios::binary);
    const std::string input{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    if (input.empty())
      continue;
    ++files;
    // As the fuzz targets size them: a 4 KiB head, the entries from the last byte.
    const std::size_t room = static_cast<unsigned char>(input.back()) % 129 * sizeof(http::field);
    if (!agrees(input, 4096, room)) {
      std::fprintf(stderr, "  in %s\n", entry->d_name);
      ++differ;
    }
  }
  closedir(dir);
  CHECK(files > 100);
  CHECK_EQ(differ, std::size_t{0});
}

namespace {
// Each buffer a heap allocation of its own, so no two are adjacent in memory.
struct separate_buffers {
  std::vector<std::vector<char>> pieces;
  std::vector<std::span<const char>> spans;
  separate_buffers(std::string_view text, std::initializer_list<std::size_t> cuts) {
    std::size_t from = 0;
    for (const std::size_t cut : cuts) {
      pieces.emplace_back(text.begin() + from, text.begin() + cut);
      from = cut;
    }
    pieces.emplace_back(text.begin() + from, text.end());
    spans.assign(pieces.begin(), pieces.end());
  }
  [[nodiscard]] bool holds(const char* p) const {
    for (const auto& piece : pieces)
      if (p >= piece.data() && p < piece.data() + piece.size())
        return true;
    return false;
  }
};
} // namespace

TEST_CASE("request parser: a value cut by a seam is copied into the arena, one in a buffer is "
          "a view") {
  const std::string_view text = "GET /path HTTP/1.1\r\nHost: example\r\nAccept: */*\r\n\r\n";
  const std::size_t cut = text.find("ample"); // inside the Host value
  const separate_buffers buffers(text, {cut});
  http::fuzzing::exact_arena arena(512);
  http::request_head h;
  http::request_parser p(h, {.max_head = 256}, arena.arena());
  parse::position at;
  REQUIRE(p.feed(buffers.spans, at) == parse::status::done);
  CHECK_EQ(at.buffer, std::size_t{1});
  CHECK_EQ(at.offset, text.size() - cut);
  CHECK_EQ(h.host, std::string_view("example"));
  CHECK(!buffers.holds(h.host.data())); // the copy, in the arena
  CHECK(h.method.data() == buffers.spans[0].data());
  CHECK(h.fields[1].value.data() == buffers.spans[1].data() + (text.find("*/*") - cut));
}

TEST_CASE("request parser: pieces adjacent in memory are one view, copying nothing") {
  // One buffer fed as it grows: every token that paused continues in place.
  const std::string text = "GET /path HTTP/1.1\r\nHost: example\r\nAccept: */*\r\n\r\n";
  http::fuzzing::exact_arena arena(2 * sizeof(http::field)); // the entries, no copy
  http::request_head h;
  http::request_parser p(h, {.max_head = 256}, arena.arena());
  std::size_t consumed = 0;
  parse::status s = parse::status::need_more;
  for (std::size_t n = 1; n <= text.size() && s == parse::status::need_more; ++n)
    s = p.feed(std::span<const char>(text).subspan(consumed, n - consumed), consumed);
  REQUIRE(s == parse::status::done);
  CHECK(h.host == "example" && h.host.data() == text.data() + text.find("example"));
  CHECK(h.target.data() == text.data() + 4);
}

TEST_CASE("request parser: rebase moves every view with the bytes, the token in progress too") {
  const std::string first = "GET /path HTTP/1.1\r\nHost: exa";
  const std::string rest = "mple\r\nAccept: */*\r\n\r\n";
  http::fuzzing::exact_arena arena(2 * sizeof(http::field));
  http::request_head h;
  http::request_parser p(h, {.max_head = 256}, arena.arena());
  std::string old_buffer = first;
  std::size_t consumed = 0;
  REQUIRE(p.feed(old_buffer, consumed) == parse::status::need_more);
  // The bytes move to a new buffer (a window carried into the next one), the rest follows
  // them there; the old buffer is overwritten.
  std::string moved = first + rest;
  p.rebase(old_buffer.data(), old_buffer.size(), moved.data());
  old_buffer.assign(old_buffer.size(), 'x');
  REQUIRE(p.feed(std::span<const char>(moved).subspan(consumed), consumed) == parse::status::done);
  CHECK(h.method == "GET" && h.target == "/path" && h.host == "example");
  // Once whole, the head is copied (as a server copies it into the request's arena) and
  // every view follows it.
  std::string copy = moved;
  p.rebase(moved.data(), moved.size(), copy.data());
  moved.assign(moved.size(), 'x');
  CHECK_EQ(h.method, std::string_view("GET"));
  CHECK_EQ(h.target, std::string_view("/path"));
  CHECK_EQ(h.host, std::string_view("example"));
  CHECK_EQ(h.fields[0].name, std::string_view("Host"));
  CHECK_EQ(h.fields[0].value, std::string_view("example"));
  CHECK_EQ(h.fields[1].name, std::string_view("Accept"));
  CHECK_EQ(h.fields[1].value, std::string_view("*/*"));
}

TEST_CASE("request parser: a token joined from many buffers grows its copy, within bounds") {
  // Two long values, each cut one byte per buffer (separate allocations, so every piece is
  // copied): the first's copy must move to larger runs as it grows, or the second's copy,
  // taken behind it, overwrites it.
  const std::string a(150, 'a'), b(150, 'b');
  const std::string text = "GET / HTTP/1.1\r\nHost: h\r\nX-A: " + a + "\r\nX-B: " + b + "\r\n\r\n";
  std::vector<std::vector<char>> pieces;
  for (const char c : text)
    pieces.emplace_back(1, c);
  const std::vector<std::span<const char>> buffers(pieces.begin(), pieces.end());
  http::fuzzing::exact_arena arena(4096);
  http::request_head h;
  http::request_parser p(h, {.max_head = 1024}, arena.arena());
  parse::position at;
  REQUIRE(p.feed(buffers, at) == parse::status::done);
  CHECK_EQ(h.find("x-a"), std::string_view(a));
  CHECK_EQ(h.find("x-b"), std::string_view(b));
  // Each of the (at most 10) tokens' copies take at most the larger of 64 bytes and 4 bytes
  // a byte; the entries' run, moved past each copy, at most 1 + 2 + 3 entries.
  CHECK(arena.arena().used() <= 10 * 64 + 4 * text.size() + 6 * sizeof(http::field));
  CHECK(arena.arena().used() >= 2 * (a.size() + b.size())); // the long values were copied
}

TEST_CASE("request parser: a token's copy grows in place while it is the arena's newest") {
  // A value cut one byte per buffer: its copy starts at 64 bytes and doubles past what it
  // holds. In place, a 251-byte token (the value and its space) ends in one run of 262
  // bytes, 198 more than a token that fits the first 64; moved at each growth it would also
  // leave the 64- and 130-byte runs behind (392 more).
  const auto used_for = [](std::size_t value_bytes) {
    const std::string text =
        "GET / HTTP/1.1\r\nHost: h\r\nX: " + std::string(value_bytes, 'v') + "\r\n\r\n";
    std::vector<std::vector<char>> pieces;
    for (const char c : text)
      pieces.emplace_back(1, c);
    const std::vector<std::span<const char>> buffers(pieces.begin(), pieces.end());
    http::fuzzing::exact_arena arena(4096);
    http::request_head h;
    http::request_parser p(h, {.max_head = 1024}, arena.arena());
    parse::position at;
    REQUIRE(p.feed(buffers, at) == parse::status::done);
    REQUIRE(h.find("x").size() == value_bytes);
    return arena.arena().used();
  };
  const std::size_t grown = used_for(250) - used_for(60);
  CHECK(grown >= 198);
  CHECK(grown < 300);
}

TEST_CASE("request parser: a token's copy the arena cannot hold refuses the head") {
  // Room for the entries but not for a 100-byte value's copy: 431, not a crash or a cut
  // value.
  const std::string text = "GET / HTTP/1.1\r\nHost: h\r\nX: " + std::string(100, 'v') + "\r\n\r\n";
  const separate_buffers buffers(text, {text.find('v') + 50});
  http::fuzzing::exact_arena arena(2 * sizeof(http::field) + 32);
  http::request_head h;
  http::request_parser p(h, {.max_head = 1024}, arena.arena());
  parse::position at;
  REQUIRE(p.feed(buffers.spans, at) == parse::status::failed);
  CHECK_EQ(p.error().status, 431);
  CHECK_EQ(std::string(p.error().reason), std::string("request head too large"));
}

TEST_CASE("request parser: the entries move to a new block when a copy follows the old one") {
  // The request line ends at a seam (a first block of the smallest size, eight entries) and
  // the ninth field's value is cut by the next one, so its copy is the arena's newest
  // allocation when that field needs room: the entries cannot grow in place and move,
  // keeping what they held.
  const std::string_view text = "GET / HTTP/1.1\r\nHost: h\r\nA: 1\r\nB: 2\r\nC: 3\r\nD: 4\r\n"
                                "E: 5\r\nF: 6\r\nG: 7\r\nI: example\r\n\r\n";
  const separate_buffers buffers(text, {16, text.find("ample")});
  http::fuzzing::exact_arena arena(1024);
  http::request_head h;
  http::request_parser p(h, {.max_head = 512}, arena.arena());
  parse::position at;
  REQUIRE(p.feed(buffers.spans, at) == parse::status::done);
  REQUIRE(h.field_count == 9);
  CHECK_EQ(h.fields[0].name, std::string_view("Host"));
  CHECK_EQ(h.fields[1].value, std::string_view("1"));
  CHECK_EQ(h.fields[7].name, std::string_view("G"));
  CHECK_EQ(h.fields[8].value, std::string_view("example"));
  CHECK(!buffers.holds(h.fields[8].value.data()));
}

TEST_CASE("request parser: fed a growing buffer, it asks for more and resumes where it stopped") {
  const std::string_view text = "\r\nPOST /x HTTP/1.1\r\nHost: a\r\nContent-Length: 3\r\n\r\nabc";
  http::fuzzing::exact_arena arena(4 * sizeof(http::field));
  http::request_head h;
  http::request_parser p(h, {.max_head = 256}, arena.arena());
  std::size_t consumed = 0;
  parse::status s = parse::status::need_more;
  std::size_t calls = 0;
  for (std::size_t n = 1; n <= text.size() && s == parse::status::need_more; ++n, ++calls) {
    CHECK(consumed < n);
    s = p.feed(text.substr(consumed, n - consumed), consumed);
  }
  REQUIRE(s == parse::status::done);
  CHECK_EQ(consumed, text.size() - 3);
  CHECK_EQ(p.head_size(), text.size() - 3);
  CHECK(h.body == http::framing::length && h.content_length == 3);
  CHECK_EQ(calls, text.size() - 3);
  // Done stays done, and consumes nothing more.
  CHECK(p.feed(text.substr(consumed), consumed) == parse::status::done);
  CHECK_EQ(consumed, text.size() - 3);
}
