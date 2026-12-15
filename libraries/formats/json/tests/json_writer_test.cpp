// The writer: structure, escaping, numbers, a full sink, refused values, misuse panics,
// and its output read back by the reader.
#include <csignal>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vtr/json/number.hpp>
#include <vtr/json/reader.hpp>
#include <vtr/json/writer.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::json;
using namespace std::literals;

namespace {

// A writer over its own buffer.
struct fixture {
  char buf[512] = {};
  writer out{buffer_sink{buf}};
  [[nodiscard]] std::string_view text() const { return out.out().view(); }
};

// Whether `f` panics (it runs in a child process, which must not return). Mirrored in
// `libraries/core/charconv/tests/charconv_format_test.cpp`: change both.
template <class F>
bool panics(F f) {
  const pid_t pid = fork();
  if (pid == 0) {
    const rlimit no_core{0, 0}; // no core dump: writing one takes about a second
    setrlimit(RLIMIT_CORE, &no_core);
    f();
    vtr::testing::exit_child(0);
  }
  int status = 0;
  waitpid(pid, &status, 0);
  return WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT;
}

// A sink that refuses everything after `limit` bytes, and counts its calls.
struct counting_sink {
  std::size_t limit;
  std::size_t used = 0;
  int calls = 0;
  bool write(std::string_view bytes) noexcept {
    ++calls;
    if (limit - used < bytes.size())
      return false;
    used += bytes.size();
    return true;
  }
};

} // namespace

TEST_CASE("json writer: commas, colons and nesting are placed by the writer") {
  fixture f;
  f.out.begin_object();
  f.out.key("a");
  f.out.begin_array();
  f.out.value(1);
  f.out.value("x");
  f.out.value(true);
  f.out.value(false);
  f.out.null();
  f.out.begin_object();
  f.out.end_object();
  f.out.begin_array();
  f.out.end_array();
  f.out.end_array();
  f.out.key("b");
  f.out.value(nullptr);
  f.out.end_object();
  CHECK_EQ(f.text(), R"({"a":[1,"x",true,false,null,{},[]],"b":null})"sv);
  CHECK(f.out.complete());
  CHECK(!f.out.failure().has_value());
  CHECK_EQ(f.out.depth(), std::size_t{0});
}

TEST_CASE("json writer: a top-level scalar is a whole text") {
  fixture f;
  CHECK(!f.out.complete());
  f.out.value("solo");
  CHECK(f.out.complete());
  CHECK_EQ(f.text(), R"("solo")"sv);
}

TEST_CASE("json writer: strings are escaped as RFC 8259 7 requires and no more") {
  fixture f;
  f.out.begin_array();
  f.out.value("q\"b\\s/\b\f\n\r\t\x01\x1f\x7f");
  f.out.value("\xc3\xa9\xf0\x9f\x98\x80\xe2\x80\xa8"); // UTF-8 passes through
  f.out.value(std::string_view("nul\0z", 5));
  f.out.end_array();
  CHECK_EQ(f.text(),
           "[\"q\\\"b\\\\s/\\b\\f\\n\\r\\t\\u0001\\u001f\x7f\",\"\xc3\xa9\xf0\x9f\x98\x80\xe2\x80"
           "\xa8\",\"nul\\u0000z\"]"sv);
}

TEST_CASE("json writer: member names are escaped like strings") {
  fixture f;
  f.out.begin_object();
  f.out.key("a\"b");
  f.out.value(1);
  f.out.end_object();
  CHECK_EQ(f.text(), R"({"a\"b":1})"sv);
}

TEST_CASE("json writer: ill-formed UTF-8 is refused as invalid_utf8") {
  for (const std::string_view bad :
       {"\xff"sv, "a\xc3"sv, "\xed\xa0\x80"sv, "\xc0\xaf"sv, "\xf4\x90\x80\x80"sv}) {
    fixture f;
    f.out.begin_array();
    f.out.value(bad);
    f.out.value(1); // nothing more is written
    f.out.end_array();
    CHECK(f.out.failure() == error::invalid_utf8);
    CHECK(!f.out.complete());
  }
}

TEST_CASE("json writer: integers are exact at every width's limits") {
  fixture f;
  f.out.begin_array();
  f.out.value(std::numeric_limits<std::int64_t>::min());
  f.out.value(std::numeric_limits<std::int64_t>::max());
  f.out.value(std::numeric_limits<std::uint64_t>::max());
  f.out.value(std::numeric_limits<std::int8_t>::min());
  f.out.value(std::uint8_t{255});
  f.out.value(0);
  f.out.value(-7L);
  f.out.end_array();
  CHECK_EQ(f.text(), "[-9223372036854775808,9223372036854775807,18446744073709551615,-128,255,0,"
                     "-7]"sv);
}

TEST_CASE("json writer: doubles are the shortest text that reads back") {
  fixture f;
  f.out.begin_array();
  f.out.value(0.1);
  f.out.value(-0.0);
  f.out.value(1e300);
  f.out.value(2.5);
  f.out.value(5e-324);
  f.out.end_array();
  CHECK_EQ(f.text(), "[0.1,-0,1e+300,2.5,5e-324]"sv);
}

TEST_CASE("json writer: NaN and infinities are refused as not_finite") {
  for (const double bad :
       {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(),
        -std::numeric_limits<double>::infinity()}) {
    fixture f;
    f.out.begin_object();
    f.out.key("v");
    f.out.value(bad);
    f.out.end_object(); // the structure is still checked; nothing more is written
    CHECK(f.out.failure() == error::not_finite);
    CHECK(!f.out.complete());
    CHECK_EQ(f.text(), R"({"v":)"sv);
  }
}

TEST_CASE(
    "json writer: a full sink is overflow; the first failure stays and nothing more is written") {
  for (std::size_t limit = 0; limit < 15; ++limit) {
    counting_sink sink{limit};
    basic_writer<counting_sink> w{sink};
    w.begin_object();
    w.key("ab");
    w.value(12345); // {"ab":12345} is 12 bytes
    w.end_object();
    if (limit < 12) {
      CHECK(w.failure() == error::overflow);
      CHECK(!w.complete());
      CHECK(w.out().used <= limit);
    } else {
      CHECK(w.complete());
      CHECK_EQ(w.out().used, std::size_t{12});
    }
  }
  counting_sink once{3};
  basic_writer<counting_sink> w{once};
  w.begin_array();
  w.value("long string");
  const int calls = w.out().calls;
  w.value(1.5);
  w.value(nullptr);
  w.end_array();
  CHECK(w.failure() == error::overflow);
  CHECK_EQ(w.out().calls, calls); // the sink is not asked again
  char tiny[2];
  basic_writer<buffer_sink> full{buffer_sink{tiny}};
  full.begin_array();
  full.value("xyz");
  full.value(std::numeric_limits<double>::quiet_NaN());
  CHECK(full.failure() == error::overflow); // the first failure is kept
}

TEST_CASE("json writer: misuse of the structure panics") {
  CHECK(panics([] {
    fixture f;
    f.out.begin_object();
    f.out.value(1); // a value without its member name
  }));
  CHECK(panics([] {
    fixture f;
    f.out.begin_array();
    f.out.key("k"); // a member name in an array
  }));
  CHECK(panics([] {
    fixture f;
    f.out.begin_array();
    f.out.end_object(); // the wrong close
  }));
  CHECK(panics([] {
    fixture f;
    f.out.end_array(); // nothing open
  }));
  CHECK(panics([] {
    fixture f;
    f.out.value(1);
    f.out.value(2); // a second top-level value
  }));
  CHECK(panics([] {
    fixture f;
    f.out.begin_object();
    f.out.key("a");
    f.out.key("b"); // the first member has no value
  }));
  CHECK(panics([] {
    fixture f;
    f.out.begin_object();
    f.out.key("a");
    f.out.end_object(); // a member name without its value
  }));
  CHECK(panics([] {
    char buf[64];
    basic_writer<buffer_sink, writer_options{.max_depth = 2}> w{buffer_sink{buf}};
    w.begin_array();
    w.begin_array();
    w.begin_array(); // past max_depth
  }));
  CHECK(!panics([] {
    char buf[64];
    basic_writer<buffer_sink, writer_options{.max_depth = 2}> w{buffer_sink{buf}};
    w.begin_array();
    w.begin_array();
    w.end_array();
    w.end_array();
  }));
}

TEST_CASE("json writer: what it writes reads back token for token") {
  fixture f;
  f.out.begin_object();
  f.out.key("s\n");
  f.out.value("\xf0\x9f\x98\x80\x01");
  f.out.key("n");
  f.out.begin_array();
  f.out.value(-12);
  f.out.value(3.25);
  f.out.end_array();
  f.out.end_object();
  reader r(f.text());
  char buf[32];
  CHECK(r.next() == token::begin_object);
  CHECK(r.next() == token::key);
  CHECK_EQ(*r.string_value(buf), "s\n"sv);
  CHECK(r.next() == token::string);
  CHECK_EQ(*r.string_value(buf), "\xf0\x9f\x98\x80\x01"sv);
  CHECK(r.next() == token::key);
  CHECK(r.next() == token::begin_array);
  CHECK(r.next() == token::number);
  CHECK_EQ(*to_integer<int>(r.text()), -12);
  CHECK(r.next() == token::number);
  CHECK_EQ(*to_double(r.text()), 3.25);
  CHECK(r.next() == token::end_array);
  CHECK(r.next() == token::end_object);
  CHECK(r.next() == token::end);
}

TEST_CASE("json writer: a buffer sink takes exactly its size and not a byte more") {
  char buf[13] = {};
  for (const std::size_t size : {std::size_t{11}, std::size_t{12}}) {
    buf[size] = '#'; // the byte after the span
    basic_writer<buffer_sink> w{buffer_sink{std::span<char>(buf, size)}};
    w.begin_object();
    w.key("ab");
    w.value(12345); // {"ab":12345} is 12 bytes
    w.end_object();
    CHECK_EQ(w.complete(), size == 12);
    CHECK_EQ(buf[size], '#');
  }
}

TEST_CASE("json writer: a UTF-8 sequence cut off by the end of the string is refused") {
  fixture f;
  const std::string_view euro = "\xe2\x82\xac"; // the view's next byte would complete it
  f.out.value(euro.substr(0, 2));
  CHECK(f.out.failure() == error::invalid_utf8);
}

template <class T>
concept writable = requires(writer& w, T v) { w.value(v); };

TEST_CASE("json writer: a character is not a value (it would be written as its code)") {
  CHECK(writable<int>);
  CHECK(writable<double>);
  CHECK(!writable<char>);
  CHECK(!writable<char8_t>);
  CHECK(!writable<char16_t>);
  CHECK(!writable<char32_t>);
  CHECK(!writable<wchar_t>);
  CHECK(!writable<const char&>);
}

TEST_CASE("json writer: signed and unsigned char are the 8-bit integers, written as numbers") {
  fixture f;
  f.out.begin_array();
  f.out.value(std::uint8_t{200});
  f.out.value(std::int8_t{-5});
  f.out.end_array();
  CHECK_EQ(f.text(), "[200,-5]"sv);
}
