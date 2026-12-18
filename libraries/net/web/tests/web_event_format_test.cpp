// web::format_event, format_comment and format_retry (event_format.hpp, decision 0117 item
// 4): the event stream's lines as WHATWG HTML 9.2.6 reads them, and the fields refused
// because they would start a line of their own.
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/event_format.hpp>

namespace web = vtr::web;
using std::string_view_literals::operator""sv;

namespace {

// `event` formatted into a buffer of exactly event_size's characters.
std::string formatted(const web::server_event& event) {
  std::string out(web::event_size(event), '#');
  const std::size_t written = web::format_event(event, std::span<char>(out.data(), out.size()));
  CHECK_EQ(written, out.size());
  return out;
}

// Whether formatting `event` into a buffer of `room` characters throws invalid_argument,
// called through a volatile pointer so the catch stays.
bool refused(const web::server_event& event, std::size_t room) {
  std::size_t (*volatile format)(const web::server_event&, std::span<char>) = web::format_event;
  std::string out(room, '#');
  try {
    (void)format(event, std::span<char>(out.data(), out.size()));
  } catch (const vtr::invalid_argument& e) {
    return e.is(vtr::errc::invalid_argument) && out == std::string(room, '#');
  }
  return false;
}

} // namespace

TEST_CASE("web event format: data alone is one data line and the blank line that "
          "dispatches it") {
  CHECK_EQ(formatted({.data = "hello"}), "data:hello\n\n"sv);
  CHECK_EQ(formatted({.data = ""}), "data:\n\n"sv);
}

TEST_CASE("web event format: data splits at LF, CR and CRLF into one data line each") {
  CHECK_EQ(formatted({.data = "a\nb\rc\r\nd"}), "data:a\ndata:b\ndata:c\ndata:d\n\n"sv);
  CHECK_EQ(formatted({.data = "end\n"}), "data:end\ndata:\n\n"sv);
  CHECK_EQ(formatted({.data = "\r\n\r"}), "data:\ndata:\ndata:\n\n"sv);
}

TEST_CASE("web event format: a name and an id come before the data, an empty id is "
          "written") {
  CHECK_EQ(formatted({.data = "x", .name = "record", .id = "42"}),
           "event:record\nid:42\ndata:x\n\n"sv);
  CHECK_EQ(formatted({.data = "x", .id = ""}), "id:\ndata:x\n\n"sv);
}

TEST_CASE("web event format: a name or id with LF or CR, or an id with NUL, is refused "
          "before anything is written") {
  CHECK(refused({.data = "x", .name = "a\nb"}, 64));
  CHECK(refused({.data = "x", .name = "a\rb"}, 64));
  CHECK(refused({.data = "x", .id = "1\n"}, 64));
  CHECK(refused({.data = "x", .id = "1\r"}, 64));
  CHECK(refused({.data = "x",
                 .id = std::string_view("1\0"
                                        "2",
                                        3)},
                64));
  // NUL in a name is the client's to keep: written.
  CHECK_EQ(formatted({.data = "x",
                      .name = std::string_view("a\0"
                                               "b",
                                               3)}),
           std::string_view("event:a\0"
                            "b\ndata:x\n\n",
                            18));
}

TEST_CASE("web event format: a buffer one character short of the event is refused") {
  const web::server_event event{.data = "a\nb", .name = "n", .id = "7"};
  const std::size_t size = web::event_size(event);
  CHECK_EQ(size, "event:n\nid:7\ndata:a\ndata:b\n\n"sv.size());
  CHECK(refused(event, size - 1));
  CHECK(!refused(event, size));
}

TEST_CASE("web event format: a comment is a colon line per line of its text, with no "
          "dispatch") {
  std::string out(web::comment_size("keep\nalive"), '#');
  CHECK_EQ(web::format_comment("keep\nalive", std::span<char>(out.data(), out.size())), out.size());
  CHECK_EQ(out, ":keep\n:alive\n"sv);
  std::string empty(web::comment_size(""), '#');
  CHECK_EQ(web::format_comment("", std::span<char>(empty.data(), empty.size())), 2u);
  CHECK_EQ(empty, ":\n"sv);
  std::string short_out(4, '#');
  std::size_t (*volatile comment)(std::string_view, std::span<char>) = web::format_comment;
  bool threw = false;
  try {
    (void)comment("keep", std::span<char>(short_out.data(), short_out.size()));
  } catch (const vtr::invalid_argument&) {
    threw = true;
  }
  CHECK(threw);
  CHECK_EQ(short_out, "####"sv);
}

TEST_CASE("web event format: retry writes its milliseconds in decimal") {
  char out[web::retry_size_max];
  CHECK_EQ(std::string_view(out, web::format_retry(0, out)), "retry:0\n"sv);
  CHECK_EQ(std::string_view(out, web::format_retry(3000, out)), "retry:3000\n"sv);
  CHECK_EQ(std::string_view(out, web::format_retry(4294967295u, out)), "retry:4294967295\n"sv);
  std::size_t (*volatile retry)(std::uint32_t, std::span<char>) = web::format_retry;
  bool threw = false;
  try {
    (void)retry(1, std::span<char>(out, web::retry_size_max - 1));
  } catch (const vtr::invalid_argument&) {
    threw = true;
  }
  CHECK(threw);
}
