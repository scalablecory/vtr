// The HTTP/3 server connection over quic's in-memory harness, against a scripted client:
// its streams and SETTINGS; requests decoded into http's request head and answered;
// bodies; QPACK's dynamic table both ways, a blocked section included; the frames and
// streams RFC 9114 refuses, each with its code; the limits answered 413 and 431; GOAWAY;
// the heap refusing each take in turn; and requests over a lossy, reordering link from
// fixed seeds.
#include <algorithm>
#include <memory>
#include <set>
#include <string>
#include <vector>
#include <vtr/http3/detail/fields.hpp>

#include <vtr/testing/panics.hpp>

#include "http3_fixture.hpp"

using namespace http3_fixture;

namespace {

std::string field(const vtr::http::request_head& head, std::string_view name) {
  for (std::uint32_t i = 0; i < head.field_count; ++i)
    if (head.fields[i].name == name)
      return std::string(head.fields[i].value);
  return "<none>";
}

} // namespace

TEST_CASE("http3 server: its control stream starts with SETTINGS, and the QPACK streams open") {
  fixture fx(h3::config{.max_field_section_size = 8000,
                        .qpack_max_table_capacity = 1024,
                        .qpack_blocked_streams = 5});
  REQUIRE(fx.start());
  REQUIRE(fx.run([&] {
    return fx.server_stream(h3::stream_type::control) &&
           fx.server_stream(h3::stream_type::qpack_encoder) &&
           fx.server_stream(h3::stream_type::qpack_decoder);
  }));
  const auto control = fx.frames(*fx.server_stream(h3::stream_type::control), 1);
  REQUIRE(!control.empty());
  CHECK_EQ(control[0].type, h3::frame_type::settings);
  CHECK(control[0].payload ==
        cat({varint(0x01), varint(1024), varint(0x06), varint(8000), varint(0x07), varint(5)}));
  // The client's SETTINGS arrived: the server's encoder took the client's capacity.
  CHECK(fx.server->peer_settings_received());
  CHECK_EQ(fx.server->peer_settings().qpack_max_table_capacity, 4096u);
  CHECK(!fx.server->closed());
}

TEST_CASE("http3 server: a GET is decoded into http's request head and answered") {
  fixture fx;
  REQUIRE(fx.start());
  std::string method, target, host, accept;
  std::uint8_t version = 0;
  fx.handler = [&](stream_id id) {
    const auto* head = fx.server->request_head(id);
    REQUIRE(head != nullptr);
    method = std::string(head->method);
    target = std::string(head->target);
    host = std::string(head->host);
    version = head->version_major;
    accept = field(*head, "accept");
    const vtr::http::field extra[] = {{"x-kind", "test"}, {"connection", "close"}};
    CHECK(fx.server->respond(id, 200, extra, text("hello")));
  };
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  fx.send(id,
          fx.headers(id, {{":method", "GET"},
                          {":scheme", "https"},
                          {":authority", "example.com"},
                          {":path", "/index.html?q=1"},
                          {"accept", "text/html"}}),
          true);
  REQUIRE(fx.run([&] { return fx.fin[id]; }));
  CHECK_EQ(method, std::string("GET"));
  CHECK_EQ(target, std::string("/index.html?q=1"));
  CHECK_EQ(host, std::string("example.com"));
  CHECK_EQ(version, 3u);
  CHECK_EQ(accept, std::string("text/html"));
  auto r = fx.read_response(id);
  CHECK_EQ(r.status, std::string("200"));
  CHECK_EQ(r.body, std::string("hello"));
  CHECK_EQ(r.fields["x-kind"], std::string("test"));
  CHECK_EQ(r.fields["content-length"], std::string("5"));
  CHECK(r.fields.count("connection") == 0); // connection-specific: never sent (4.2)
  CHECK_EQ(fx.server->statistics().requests, 1u);
  CHECK_EQ(fx.server->statistics().responses, 1u);
}

TEST_CASE("http3 server: a HEAD response and a 204 carry no DATA") {
  fixture fx;
  REQUIRE(fx.start());
  fx.handler = [&](stream_id id) {
    const auto* head = fx.server->request_head(id);
    CHECK(fx.server->respond(id, head->target == "/none" ? 204 : 200, {}, text("body")));
  };
  const stream_id a = fx.open(vtr::quic::stream_kind::bidi);
  fx.send(a,
          fx.headers(
              a, {{":method", "HEAD"}, {":scheme", "https"}, {":authority", "x"}, {":path", "/"}}),
          true);
  const stream_id b = fx.get("/none");
  REQUIRE(fx.run([&] { return fx.fin[a] && fx.fin[b]; }));
  auto ra = fx.read_response(a);
  auto rb = fx.read_response(b);
  CHECK_EQ(ra.status, std::string("200"));
  CHECK_EQ(ra.fields["content-length"], std::string("4"));
  CHECK_EQ(ra.body, std::string(""));
  CHECK_EQ(rb.status, std::string("204"));
  CHECK(rb.fields.count("content-length") == 0);
  for (const auto& fr : fx.frames(b))
    CHECK(fr.type != h3::frame_type::data);
}

TEST_CASE("http3 server: a body in several DATA frames is gathered, unknown frames skipped") {
  fixture fx;
  REQUIRE(fx.start());
  std::string body;
  fx.handler = [&](stream_id id) {
    body = as_text(fx.server->request_body(id));
    CHECK_EQ(fx.server->request_head(id)->content_length, 11u);
    CHECK(fx.server->respond(id, 201, {}, {}));
  };
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  fx.send(id, fx.headers(id, {{":method", "POST"},
                              {":scheme", "https"},
                              {":authority", "x"},
                              {":path", "/up"},
                              {"content-length", "11"}}));
  fx.send(id, frame(h3::frame_type::data, text("hello ")));
  fx.send(id, frame(0x21, text("grease"))); // a reserved type: skipped (7.2.8)
  fx.send(id, frame(h3::frame_type::data, text("world")), true);
  REQUIRE(fx.run([&] { return fx.fin[id]; }));
  CHECK_EQ(body, std::string("hello world"));
  CHECK_EQ(fx.read_response(id).status, std::string("201"));
  CHECK_EQ(fx.server->statistics().skipped_frames, 1u);
}

TEST_CASE("http3 server: a Content-Length the DATA disagrees with is H3_MESSAGE_ERROR") {
  for (const char* sent : {"hello", "hello world, longer"}) {
    fixture fx;
    REQUIRE(fx.start());
    echo_path(fx);
    const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
    fx.send(id, fx.headers(id, {{":method", "POST"},
                                {":scheme", "https"},
                                {":authority", "x"},
                                {":path", "/up"},
                                {"content-length", "11"}}));
    // DATA past the length is refused as it arrives, before the stream ends; short of it,
    // at the end.
    const bool longer = std::string_view(sent).size() > 11;
    fx.send(id, frame(h3::frame_type::data, text(sent)), !longer);
    REQUIRE(fx.run([&] { return fx.reset_code.count(id) != 0; }));
    CHECK_EQ(fx.reset_code[id], h3::code(h3::error_code::message_error));
    CHECK(fx.offered.empty());
    CHECK(!fx.server->closed());
  }
}

TEST_CASE("http3 server: Cookie crumbs are joined for the handler (4.2.1)") {
  fixture fx;
  REQUIRE(fx.start());
  std::string cookie;
  int cookie_fields = 0;
  fx.handler = [&](stream_id id) {
    const auto& head = *fx.server->request_head(id);
    cookie = field(head, "cookie");
    for (std::uint32_t i = 0; i < head.field_count; ++i)
      cookie_fields += head.fields[i].name == "cookie" ? 1 : 0;
    CHECK(fx.server->respond(id, 200, {}, {}));
  };
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  fx.send(id,
          fx.headers(id, {{":method", "GET"},
                          {":scheme", "https"},
                          {":authority", "x"},
                          {":path", "/"},
                          {"cookie", "a=1"},
                          {"accept", "*/*"},
                          {"cookie", "b=2"}}),
          true);
  REQUIRE(fx.run([&] { return fx.fin[id]; }));
  CHECK_EQ(cookie, std::string("a=1; b=2"));
  CHECK_EQ(cookie_fields, 1); // one joined field, not the crumbs beside it
}

TEST_CASE("http3 server: requests that break 4.2 or 4.3.1 are reset with H3_MESSAGE_ERROR") {
  using fields = std::initializer_list<std::pair<std::string_view, std::string_view>>;
  // Each breaks one rule: the others name an authority.
  const fields bad[] = {
      {{":method", "GET"}, {":scheme", "https"}, {":authority", "x"}}, // no :path
      {{":method", "GET"}, {":authority", "x"}, {":path", "/"}},       // no :scheme
      {{":scheme", "https"}, {":authority", "x"}, {":path", "/"}},     // no :method
      {{":method", "GET"},
       {":scheme", "https"},
       {":authority", "x"},
       {":path", "/"},
       {":path", "/"}},
      {{":method", "GET"},
       {":scheme", "https"},
       {":authority", "x"},
       {":path", "/"},
       {":status", "2"}},
      {{":method", "GET"}, {":scheme", "https"}, {":path", "/"}, {"a", "b"}, {":authority", "x"}},
      {{":method", "GET"},
       {":scheme", "https"},
       {":authority", "x"},
       {":path", "/"},
       {"connection", "c"}},
      {{":method", "GET"},
       {":scheme", "https"},
       {":authority", "x"},
       {":path", "/"},
       {"te", "gzip"}},
      {{":method", "GET"},
       {":scheme", "https"},
       {":authority", "x"},
       {":path", "/"},
       {"x", "a\nb"}},
      // The rest of 4.2's value rule: CR, NUL, and SP or HTAB at either end.
      {{":method", "GET"},
       {":scheme", "https"},
       {":authority", "x"},
       {":path", "/"},
       {"x", "a\rb"}},
      {{":method", "GET"},
       {":scheme", "https"},
       {":authority", "x"},
       {":path", "/"},
       {"x", std::string_view("a\0b", 3)}},
      {{":method", "GET"}, {":scheme", "https"}, {":authority", "x"}, {":path", "/"}, {"x", " a"}},
      {{":method", "GET"}, {":scheme", "https"}, {":authority", "x"}, {":path", "/"}, {"x", "a\t"}},
      {{":method", "GET"},
       {":scheme", "https"},
       {":authority", "x"},
       {":path", "/"},
       {"content-length", "1x"}},
      {{":method", "GET"},
       {":scheme", "https"},
       {":authority", "a"},
       {":path", "/"},
       {"host", "b"}},
      {{":method", "CONNECT"}, {":scheme", "https"}, {":authority", "a"}, {":path", "/"}},
      // 4.3.1: http and https need an authority, by :authority or Host, and not an empty one.
      {{":method", "GET"}, {":scheme", "https"}, {":path", "/"}},
      {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}},
      {{":method", "GET"}, {":scheme", "https"}, {":authority", ""}, {":path", "/"}},
      {{":method", "GET"}, {":scheme", "https"}, {":path", "/"}, {"host", ""}},
      {{":method", "GET"}, {":scheme", "https"}, {":authority", "x"}, {":path", "*"}},
      {{":method", "GET"}, {":scheme", "https"}, {":authority", "x"}, {":path", "a"}},
      {{":method", "GET"}, {":scheme", ""}, {":authority", "x"}, {":path", "/"}},
      {{":method", "GET"}, {":scheme", "1x"}, {":authority", "x"}, {":path", "/"}},
      {{":method", "GET"}, {":scheme", "h_s"}, {":authority", "x"}, {":path", "/"}},
      {{":method", "GET"}, {":scheme", "https"}, {":authority", "x\"y"}, {":path", "/"}},
      {{":method", "GET"}, {":scheme", "https"}, {":authority", "x%4"}, {":path", "/"}},
      {{":method", "GET"}, {":scheme", "https"}, {":authority", "x%4g"}, {":path", "/"}},
      {{":method", "GET"}, {":scheme", "https"}, {":authority", "u@x"}, {":path", "/"}},
      {{":method", "G(T"}, {":scheme", "https"}, {":authority", "x"}, {":path", "/"}},
      {{":method", "CONNECT"}, {":authority", "x{y"}},
      // Names, Host, :path and Content-Length (4.2, 4.3.1, 4.1.2).
      {{":method", "GET"}, {":scheme", "https"}, {":authority", "x"}, {":path", "/"}, {"", "1"}},
      {{":method", "GET"}, {":scheme", "https"}, {":authority", "x"}, {":path", "/"}, {"x y", "1"}},
      {{":method", "GET"}, {":scheme", "https"}, {":path", "/"}, {"host", "a"}, {"host", "b"}},
      {{":method", "GET"}, {":scheme", "https"}, {":authority", "x"}, {":path", ""}},
      {{":method", "GET"}, {":scheme", "http"}, {":authority", "x"}, {":path", ""}},
      {{":method", "POST"},
       {":scheme", "https"},
       {":authority", "x"},
       {":path", "/"},
       {"content-length", "1"},
       {"content-length", "2"}},
      {{":method", "POST"},
       {":scheme", "https"},
       {":authority", "x"},
       {":path", "/"},
       {"content-length", "18446744073709551616"}}, // 2^64
      {{":method", "POST"},
       {":scheme", "https"},
       {":authority", "x"},
       {":path", "/"},
       {"content-length", "99999999999999999999"}},
  };
  for (const fields& line : bad) {
    fixture fx;
    REQUIRE(fx.start());
    echo_path(fx);
    const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
    fx.send(id, fx.headers(id, line), true);
    REQUIRE(fx.run([&] { return fx.reset_code.count(id) != 0; }));
    CHECK_EQ(fx.reset_code[id], h3::code(h3::error_code::message_error));
    CHECK(fx.offered.empty());
    CHECK(!fx.server->closed());
    CHECK_EQ(fx.server->statistics().stream_errors, 1u);
  }
}

TEST_CASE("http3 server: Host names the authority when :authority is absent (4.3.1)") {
  using fields = std::initializer_list<std::pair<std::string_view, std::string_view>>;
  // Host alone for https; a scheme without a mandatory authority needs neither.
  // Two arrays: an initializer_list inside a pair would outlive its elements.
  const fields good[] = {
      {{":method", "GET"}, {":scheme", "https"}, {":path", "/"}, {"host", "h.example"}},
      {{":method", "GET"}, {":scheme", "urn"}, {":path", "/"}},
  };
  const std::string_view hosts[] = {"h.example", ""};
  for (std::size_t i = 0; i < std::size(good); ++i) {
    const fields& line = good[i];
    const std::string_view want = hosts[i];
    fixture fx;
    REQUIRE(fx.start());
    std::string host = "unset";
    fx.handler = [&](stream_id id) {
      const auto* head = fx.server->request_head(id);
      REQUIRE(head != nullptr);
      host = std::string(head->host);
      CHECK(fx.server->respond(id, 204, {}, text("")));
    };
    const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
    fx.send(id, fx.headers(id, line), true);
    REQUIRE(fx.run([&] { return fx.fin[id]; }));
    CHECK_EQ(host, std::string(want));
    CHECK_EQ(fx.server->statistics().stream_errors, 0u);
    CHECK_EQ(fx.read_response(id).status, std::string("204"));
  }
}

TEST_CASE("http3 server: requests at the edge of 4.2, 4.3.1 and 4.4 reach the handler") {
  using fields = std::initializer_list<std::pair<std::string_view, std::string_view>>;
  // Each is the accepted side of a refusal in the table above: TE's token in any case, an
  // asterisk with OPTIONS, an authority's IP literal, port and percent-encoded octet, a
  // scheme's digits and "+-.", userinfo where the scheme is not http or https, a CONNECT.
  const fields good[] = {
      {{":method", "GET"},
       {":scheme", "https"},
       {":authority", "x"},
       {":path", "/"},
       {"te", "TRAiLERS"},
       {"x", "a b\tc"}}, // SP and HTAB inside a value
      {{":method", "OPTIONS"}, {":scheme", "https"}, {":authority", "x"}, {":path", "*"}},
      {{":method", "GET"}, {":scheme", "https"}, {":authority", "[::1]:443"}, {":path", "/"}},
      {{":method", "GET"},
       {":scheme", "https"},
       {":authority", "a-b.c_~%4A!$&'()*+,;=:9"},
       {":path", "/"}},
      {{":method", "GET"}, {":scheme", "c0ap+t-c.p"}, {":authority", "u@x"}, {":path", "a"}},
      {{":method", "CONNECT"}, {":authority", "x:443"}},
  };
  const std::string_view methods[] = {"GET", "OPTIONS", "GET", "GET", "GET", "CONNECT"};
  const std::string_view targets[] = {"/", "*", "/", "/", "a", "x:443"};
  for (std::size_t i = 0; i < std::size(good); ++i) {
    fixture fx;
    REQUIRE(fx.start());
    std::string method = "unset", target = "unset";
    fx.handler = [&](stream_id id) {
      const auto* head = fx.server->request_head(id);
      REQUIRE(head != nullptr);
      method = std::string(head->method);
      target = std::string(head->target);
      CHECK(fx.server->respond(id, 204, {}, text("")));
    };
    const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
    fx.send(id, fx.headers(id, good[i]), true);
    REQUIRE(fx.run([&] { return fx.fin[id]; }));
    CHECK_EQ(method, std::string(methods[i]));
    CHECK_EQ(target, std::string(targets[i]));
    CHECK_EQ(fx.server->statistics().stream_errors, 0u);
    CHECK_EQ(fx.read_response(id).status, std::string("204"));
  }
}

TEST_CASE("http3 server: a percent-encoded octet cut off by an authority's end is refused") {
  // Exact-size heap copies: a read past the view's end is ASan's to see (a decoded value is
  // a view into a longer buffer, whose next bytes could be hex digits).
  for (const std::string_view text : {std::string_view("x%4"), std::string_view("x%")}) {
    const auto copy = std::make_unique<char[]>(text.size());
    std::copy(text.begin(), text.end(), copy.get());
    CHECK(!h3::detail::authority_syntax({copy.get(), text.size()}));
  }
  CHECK(h3::detail::authority_syntax("x%4A"));
}

TEST_CASE("http3 server: an uppercase field name is H3_MESSAGE_ERROR (4.2)") {
  // The client's encoder lowercases names; this section is written by hand: Literal Field
  // Line with Literal Name "X-A" after the four request pseudo fields as static references.
  fixture fx;
  REQUIRE(fx.start());
  echo_path(fx);
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  // Prefix 00 00; :method GET (17), :scheme https (23), :path / (1), then 0x23 "X-A" 0x01 "b".
  const std::vector<std::byte> section =
      cat({{std::byte{0x00}, std::byte{0x00}},
           {std::byte{0xd1}, std::byte{0xd7}, std::byte{0xc1}, std::byte{0x23}},
           text("X-A"),
           {std::byte{0x01}},
           text("b")});
  fx.send(id, frame(h3::frame_type::headers, section), true);
  REQUIRE(fx.run([&] { return fx.reset_code.count(id) != 0; }));
  CHECK_EQ(fx.reset_code[id], h3::code(h3::error_code::message_error));
}

TEST_CASE("http3 server: a request stream out of frame order closes the connection") {
  struct bad_stream {
    std::vector<std::byte> bytes;
    h3::error_code code;
  };
  const auto get = [](fixture& fx, stream_id id) {
    return fx.headers(
        id, {{":method", "GET"}, {":scheme", "https"}, {":authority", "x"}, {":path", "/"}});
  };
  for (int which = 0; which < 6; ++which) {
    fixture fx;
    REQUIRE(fx.start());
    echo_path(fx);
    const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
    const std::vector<std::byte> head = get(fx, id);
    const bad_stream cases[] = {
        {frame(h3::frame_type::data, text("x")), h3::error_code::frame_unexpected}, // 4.1
        {cat({head, fx.headers(id, {{"x-t", "1"}}), head}),
         h3::error_code::frame_unexpected},                                // after the trailers
        {frame(0x06, text("12345678")), h3::error_code::frame_unexpected}, // HTTP/2's PING
        {frame(h3::frame_type::settings, {}), h3::error_code::frame_unexpected},      // 7.2.4
        {frame(h3::frame_type::goaway, varint(0)), h3::error_code::frame_unexpected}, // 7.2.6
        {cat({head, varint(h3::frame_type::data), varint(10), text("abc")}),
         h3::error_code::frame_error}, // 7.1: cut by the stream's end
    };
    fx.send(id, cases[which].bytes, true);
    CHECK(closed_with(fx, cases[which].code));
  }
}

TEST_CASE("http3 server: a request stream that ends before its HEADERS is H3_REQUEST_INCOMPLETE") {
  fixture fx;
  REQUIRE(fx.start());
  echo_path(fx);
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  fx.send(id, frame(0x21, text("x")), true); // only an unknown frame
  REQUIRE(fx.run([&] { return fx.reset_code.count(id) != 0; }));
  CHECK_EQ(fx.reset_code[id], h3::code(h3::error_code::request_incomplete));
  CHECK(!fx.server->closed());
}

TEST_CASE("http3 server: control stream frames out of place close the connection") {
  struct bad_control {
    std::vector<std::byte> bytes; // after the stream type
    h3::error_code code;
  };
  const auto settings = frame(h3::frame_type::settings, {});
  const bad_control cases[] = {
      {frame(h3::frame_type::goaway, varint(0)), h3::error_code::missing_settings},
      {cat({settings, settings}), h3::error_code::frame_unexpected},
      {cat({settings, frame(h3::frame_type::data, text("x"))}), h3::error_code::frame_unexpected},
      {cat({settings, frame(h3::frame_type::headers, text("x"))}),
       h3::error_code::frame_unexpected},
      {cat({settings, frame(h3::frame_type::push_promise, varint(0))}),
       h3::error_code::frame_unexpected},
      {cat({settings, frame(0x08, varint(0))}), h3::error_code::frame_unexpected}, // WINDOW_UPDATE
      {cat({settings, frame(h3::frame_type::cancel_push, varint(0))}), h3::error_code::id_error},
      {cat({settings, frame(h3::frame_type::max_push_id, varint(5)),
            frame(h3::frame_type::max_push_id, varint(4))}),
       h3::error_code::id_error},
      {cat({settings, frame(h3::frame_type::goaway, varint(8)),
            frame(h3::frame_type::goaway, varint(12))}),
       h3::error_code::id_error},
      {cat({settings, frame(h3::frame_type::goaway, cat({varint(1), varint(2)}))}),
       h3::error_code::frame_error}, // two integers
      {frame(h3::frame_type::settings, cat({varint(0x02), varint(1)})),
       h3::error_code::settings_error}, // HTTP/2's ENABLE_PUSH
      {frame(h3::frame_type::settings, cat({varint(0x06), varint(1), varint(0x06), varint(2)})),
       h3::error_code::settings_error}, // twice
      {frame(h3::frame_type::settings, cat({varint(0x06)})), h3::error_code::frame_error},
  };
  for (const bad_control& c : cases) {
    fixture fx;
    REQUIRE(fx.start(false));
    const stream_id control = fx.open(vtr::quic::stream_kind::uni);
    fx.send(control, cat({varint(h3::stream_type::control), c.bytes}));
    CHECK(closed_with(fx, c.code));
  }
}

TEST_CASE("http3 server: GOAWAY and MAX_PUSH_ID within the rules, and unknown settings, pass") {
  fixture fx;
  REQUIRE(fx.start(false));
  const stream_id control = fx.open(vtr::quic::stream_kind::uni);
  fx.send(control, cat({varint(h3::stream_type::control),
                        frame(h3::frame_type::settings,
                              cat({varint(0x21), varint(7), varint(0x01), varint(64)})),
                        frame(h3::frame_type::max_push_id, varint(4)),
                        frame(h3::frame_type::max_push_id, varint(4)),
                        frame(h3::frame_type::goaway, varint(12)),
                        frame(h3::frame_type::goaway, varint(8)), frame(0x2a, text("grease"))}));
  fx.settle();
  CHECK(!fx.server->closed());
  CHECK(fx.server->peer_settings_received());
  CHECK_EQ(fx.server->peer_settings().qpack_max_table_capacity, 64u);
}

TEST_CASE("http3 server: the peer's streams by type, each critical one at most once") {
  struct uni_case {
    std::uint64_t type;
    bool second; // opened again after the client's own
    h3::error_code code;
  };
  const uni_case cases[] = {
      {h3::stream_type::control, true, h3::error_code::stream_creation_error},
      {h3::stream_type::qpack_encoder, true, h3::error_code::stream_creation_error},
      {h3::stream_type::qpack_decoder, true, h3::error_code::stream_creation_error},
      {h3::stream_type::push, false, h3::error_code::stream_creation_error}, // 6.2.2
  };
  for (const uni_case& c : cases) {
    fixture fx;
    REQUIRE(fx.start());
    const stream_id id = fx.open(vtr::quic::stream_kind::uni);
    fx.send(id, varint(c.type));
    CHECK(closed_with(fx, c.code));
  }
}

TEST_CASE("http3 server: an unknown stream type is refused with STOP_SENDING, and served on") {
  fixture fx;
  REQUIRE(fx.start());
  echo_path(fx);
  const stream_id odd = fx.open(vtr::quic::stream_kind::uni);
  fx.send(odd, cat({varint(0x21), text("ignored")})); // a reserved type (6.2.3)
  REQUIRE(fx.run([&] { return fx.stop_code.count(odd) != 0; }));
  CHECK_EQ(fx.stop_code[odd], h3::code(h3::error_code::stream_creation_error));
  CHECK_EQ(fx.server->statistics().refused_streams, 1u);
  const stream_id id = fx.get("/after");
  REQUIRE(fx.run([&] { return fx.fin[id]; }));
  CHECK_EQ(fx.read_response(id).body, std::string("/after"));
}

TEST_CASE("http3 server: a critical stream that ends or is reset is H3_CLOSED_CRITICAL_STREAM") {
  for (int which = 0; which < 4; ++which) {
    fixture fx;
    REQUIRE(fx.start());
    const stream_id id = which % 3 == 0 ? fx.control
                         : which == 1   ? fx.encoder_stream
                                        : fx.decoder_stream;
    if (which == 3)
      (void)fx.net.client.reset_stream(id, 0x101);
    else
      fx.send(id, {}, true);
    CHECK(closed_with(fx, h3::error_code::closed_critical_stream));
  }
}

TEST_CASE("http3 server: QPACK's dynamic table both ways, a blocked section waits and decodes") {
  fixture fx;
  REQUIRE(fx.start());
  echo_path(fx);
  // The client's encoder takes the server's table (4096, 16 blocked streams by default).
  std::byte setup[16];
  const std::size_t n = fx.enc->configure(setup, 4096, 16);
  fx.send(fx.encoder_stream, std::vector<std::byte>(setup, setup + n));
  // The first request inserts its fields: its section references entries the server
  // has not received, so it blocks until the encoder stream is sent.
  const stream_id a = fx.open(vtr::quic::stream_kind::bidi);
  std::vector<std::byte> ins;
  const auto sec = fx.section(a,
                              {{":method", "GET"},
                               {":scheme", "https"},
                               {":authority", "dynamic.example"},
                               {":path", "/a"},
                               {"x-custom", "one"}},
                              &ins);
  REQUIRE(!ins.empty());
  fx.send(a, frame(h3::frame_type::headers, sec), true);
  fx.settle();
  CHECK_EQ(fx.server->statistics().blocked, 1u);
  CHECK(fx.offered.empty());
  fx.send(fx.encoder_stream, ins);
  REQUIRE(fx.run([&] { return fx.fin[a]; }));
  CHECK_EQ(fx.read_response(a).body, std::string("/a"));
  // The server acknowledged the section on its decoder stream (RFC 9204 4.4.1).
  REQUIRE(fx.run([&] {
    return fx.server_stream(h3::stream_type::qpack_decoder).has_value() &&
           fx.received[*fx.server_stream(h3::stream_type::qpack_decoder)].size() > 1;
  }));
  {
    const auto& d = fx.received[*fx.server_stream(h3::stream_type::qpack_decoder)];
    const std::size_t used = *fx.enc->on_decoder_stream(std::span<const std::byte>(d).subspan(1));
    CHECK_EQ(used, d.size() - 1);
    CHECK_EQ(fx.enc->unacknowledged(), 0u);
  }
  // A second request references the same entries: no instructions, no block.
  const stream_id b = fx.open(vtr::quic::stream_kind::bidi);
  std::vector<std::byte> ins2;
  const auto sec2 = fx.section(b,
                               {{":method", "GET"},
                                {":scheme", "https"},
                                {":authority", "dynamic.example"},
                                {":path", "/a"},
                                {"x-custom", "one"}},
                               &ins2);
  CHECK(ins2.empty());
  fx.send(b, frame(h3::frame_type::headers, sec2), true);
  REQUIRE(fx.run([&] { return fx.fin[b]; }));
  CHECK_EQ(fx.server->statistics().blocked, 1u);
  // The server's encoder used the client's table for the responses.
  CHECK(fx.server->qpack_encoder().stats().inserts > 0);
  CHECK(fx.dec->insert_count() > 0);
  auto rb = fx.read_response(b);
  CHECK_EQ(rb.status, std::string("200"));
  CHECK_EQ(rb.fields["x-method"], std::string("GET"));
}

TEST_CASE("http3 server: blocked streams past its setting are QPACK_DECOMPRESSION_FAILED") {
  fixture fx(h3::config{.qpack_blocked_streams = 1});
  REQUIRE(fx.start());
  std::byte setup[16];
  const std::size_t n = fx.enc->configure(setup, 4096, 2); // the client exceeds the server's 1
  fx.send(fx.encoder_stream, std::vector<std::byte>(setup, setup + n));
  for (const char* path : {"/one", "/two"}) {
    const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
    std::vector<std::byte> ins;
    const auto sec = fx.section(
        id, {{":method", "GET"}, {":scheme", "https"}, {":authority", "x"}, {":path", path}}, &ins);
    REQUIRE(!ins.empty());
    fx.send(id, frame(h3::frame_type::headers, sec), true);
  }
  CHECK(closed_with(fx, h3::error_code::qpack_decompression_failed));
}

TEST_CASE("http3 server: bad encoder or decoder stream instructions close the connection") {
  {
    fixture fx;
    REQUIRE(fx.start());
    // Set Dynamic Table Capacity 4097, past the server's 4096 (RFC 9204 4.3.1).
    fx.send(fx.encoder_stream, {std::byte{0x3f}, std::byte{0xe2}, std::byte{0x1f}});
    CHECK(closed_with(fx, h3::error_code::qpack_encoder_stream_error));
  }
  {
    fixture fx;
    REQUIRE(fx.start());
    fx.send(fx.decoder_stream, {std::byte{0x00}}); // an Insert Count Increment of 0
    CHECK(closed_with(fx, h3::error_code::qpack_decoder_stream_error));
  }
  {
    fixture fx;
    REQUIRE(fx.start());
    const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
    fx.send(id, frame(h3::frame_type::headers, {std::byte{0x00}}), true); // no Delta Base
    CHECK(closed_with(fx, h3::error_code::qpack_decompression_failed));
  }
}

TEST_CASE("http3 server: an insert no section references is acknowledged by Insert Count "
          "Increment") {
  fixture fx;
  REQUIRE(fx.start());
  // Set Dynamic Table Capacity 100, then Insert With Literal Name "abc: xyz" (RFC 9204
  // 4.3.1, 4.3.3).
  fx.send(fx.encoder_stream, cat({{std::byte{0x3f}, std::byte{0x45}, std::byte{0x43}},
                                  text("abc"),
                                  {std::byte{0x03}},
                                  text("xyz")}));
  REQUIRE(fx.run([&] {
    const auto d = fx.server_stream(h3::stream_type::qpack_decoder);
    return d && fx.received[*d].size() > 1;
  }));
  const auto& d = fx.received[*fx.server_stream(h3::stream_type::qpack_decoder)];
  // The stream's type, then Insert Count Increment 1 (4.4.3).
  CHECK(d == std::vector<std::byte>({std::byte{0x03}, std::byte{0x01}}));
  CHECK_EQ(fx.server->qpack_decoder().insert_count(), 1u);
}

TEST_CASE("http3 server: a field section past its limit is answered 431") {
  fixture fx(h3::config{.max_field_section_size = 200});
  REQUIRE(fx.start());
  echo_path(fx);
  const std::string big(300, 'v');
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  fx.send(id,
          fx.headers(id, {{":method", "GET"},
                          {":scheme", "https"},
                          {":authority", "x"},
                          {":path", "/"},
                          {"x-big", big}}),
          true);
  REQUIRE(fx.run([&] { return fx.fin[id]; }));
  CHECK_EQ(fx.read_response(id).status, std::string("431"));
  CHECK(fx.offered.empty());
  // Past four times the limit it is not even gathered: the same answer, and its section,
  // never decoded, is cancelled on the decoder stream (RFC 9204 4.4.2).
  const std::string huge(1100, 'v');
  const stream_id id2 = fx.open(vtr::quic::stream_kind::bidi);
  const auto big_frame = fx.headers(id2, {{":method", "GET"},
                                          {":scheme", "https"},
                                          {":authority", "x"},
                                          {":path", "/"},
                                          {"x-big", huge}});
  REQUIRE(big_frame.size() > 4 * 200 + 3); // the payload passes four times the limit
  fx.send(id2, big_frame, true);
  REQUIRE(fx.run([&] { return fx.fin[id2]; }));
  CHECK_EQ(fx.read_response(id2).status, std::string("431"));
  REQUIRE(fx.run([&] {
    const auto d = fx.server_stream(h3::stream_type::qpack_decoder);
    return d && fx.received[*d].size() > 1;
  }));
  std::byte cancel[10];
  const std::size_t cancel_size = qp::decoder::stream_cancellation(cancel, id2);
  const auto& decoder_bytes = fx.received[*fx.server_stream(h3::stream_type::qpack_decoder)];
  CHECK(std::vector<std::byte>(decoder_bytes.end() - static_cast<std::ptrdiff_t>(cancel_size),
                               decoder_bytes.end()) ==
        std::vector<std::byte>(cancel, cancel + cancel_size));
  CHECK_EQ(fx.server->statistics().answered_here, 2u);
  CHECK(!fx.server->closed());
}

namespace {
std::vector<std::byte>
post_with_trailers(fixture& fx, stream_id id,
                   std::initializer_list<std::pair<std::string_view, std::string_view>> trailers) {
  return cat(
      {fx.headers(
           id, {{":method", "POST"}, {":scheme", "https"}, {":authority", "x"}, {":path", "/up"}}),
       frame(h3::frame_type::data, text("body")), fx.headers(id, trailers)});
}
} // namespace

TEST_CASE("http3 server: a request's trailers are kept with its head, in its arena") {
  fixture fx;
  REQUIRE(fx.start());
  std::vector<std::pair<std::string, std::string>> got;
  std::string body;
  fx.handler = [&](stream_id id) {
    const auto* head = fx.server->request_head(id);
    REQUIRE(head != nullptr);
    for (const vtr::http::field& f : head->trailers())
      got.emplace_back(f.name, f.value);
    body = as_text(fx.server->request_body(id));
    CHECK(fx.server->respond(id, 200, {}, {}));
  };
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  fx.send(id, post_with_trailers(fx, id, {{"x-checksum", "abc"}, {"x-n", "2"}}), true);
  REQUIRE(fx.run([&] { return fx.fin[id]; }));
  CHECK_EQ(body, std::string("body"));
  CHECK_EQ(got.size(), 2u);
  REQUIRE(got.size() == 2);
  CHECK_EQ(got[0].first, std::string("x-checksum"));
  CHECK_EQ(got[0].second, std::string("abc"));
  CHECK_EQ(got[1].first, std::string("x-n"));
  CHECK_EQ(fx.read_response(id).status, std::string("200"));
}

TEST_CASE("http3 server: trailers with a pseudo-header or a field 4.2 refuses are "
          "H3_MESSAGE_ERROR") {
  using fields = std::initializer_list<std::pair<std::string_view, std::string_view>>;
  const fields bad[] = {
      {{":path", "/"}},          // 4.3: pseudo-header fields never in trailers
      {{"x", "1"}, {":a", "b"}}, // nor after a regular field
      {{"connection", "c"}},     // connection-specific (4.2)
      {{"te", "gzip"}},
      {{"x", "a\nb"}}, // an invalid value
      {{"x y", "1"}},  // not a token
  };
  for (std::size_t which = 0; which < std::size(bad); ++which) {
    fixture fx;
    REQUIRE(fx.start());
    echo_path(fx);
    const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
    fx.send(id, post_with_trailers(fx, id, bad[which]), true);
    const bool reset = fx.run([&] { return fx.reset_code.count(id) != 0; });
    if (!reset)
      CHECK_EQ(which, std::size(bad)); // names the case
    REQUIRE(reset);
    CHECK_EQ(fx.reset_code[id], h3::code(h3::error_code::message_error));
    CHECK(fx.offered.empty());
    CHECK(!fx.server->closed());
    CHECK_EQ(fx.server->statistics().stream_errors, 1u);
  }
  {
    // An uppercase name, by hand (the client's encoder lowercases): prefix 00 00, then
    // Literal Field Line with Literal Name 0x23 "X-A" 0x01 "b".
    fixture fx;
    REQUIRE(fx.start());
    echo_path(fx);
    const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
    const std::vector<std::byte> upper = cat({{std::byte{0x00}, std::byte{0x00}, std::byte{0x23}},
                                              text("X-A"),
                                              {std::byte{0x01}},
                                              text("b")});
    fx.send(id,
            cat({fx.headers(id, {{":method", "POST"},
                                 {":scheme", "https"},
                                 {":authority", "x"},
                                 {":path", "/up"}}),
                 frame(h3::frame_type::headers, upper)}),
            true);
    REQUIRE(fx.run([&] { return fx.reset_code.count(id) != 0; }));
    CHECK_EQ(fx.reset_code[id], h3::code(h3::error_code::message_error));
  }
  // Valid trailers (TE: trailers included, a token in any case) pass: the request is served.
  fixture fx;
  REQUIRE(fx.start());
  echo_path(fx);
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  fx.send(id, post_with_trailers(fx, id, {{"x", "1"}, {"te", "Trailers"}}), true);
  REQUIRE(fx.run([&] { return fx.fin[id]; }));
  CHECK_EQ(fx.read_response(id).status, std::string("200"));
}

TEST_CASE("http3 server: trailers past the field section limit are answered 431") {
  fixture fx(h3::config{.max_field_section_size = 200});
  REQUIRE(fx.start());
  echo_path(fx);
  const std::string big(300, 'v');
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  const auto request = post_with_trailers(fx, id, {{"x-big", big}});
  fx.send(id, request, true);
  REQUIRE(fx.run([&] { return fx.fin[id]; }));
  CHECK_EQ(fx.read_response(id).status, std::string("431"));
  CHECK(fx.offered.empty());
  CHECK_EQ(fx.server->statistics().answered_here, 1u);
}

TEST_CASE("http3 server: a body past max_body is answered 413 and the rest refused") {
  fixture fx(h3::config{.max_body = 10});
  REQUIRE(fx.start());
  echo_path(fx);
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  fx.send(
      id,
      fx.headers(
          id, {{":method", "POST"}, {":scheme", "https"}, {":authority", "x"}, {":path", "/up"}}));
  fx.send(id, frame(h3::frame_type::data, text("0123456789abc")));
  REQUIRE(fx.run([&] { return fx.fin[id]; }));
  CHECK_EQ(fx.read_response(id).status, std::string("413"));
  REQUIRE(fx.run([&] { return fx.stop_code.count(id) != 0; }));
  CHECK_EQ(fx.stop_code[id], h3::code(h3::error_code::no_error)); // 4.1.2
  CHECK(fx.offered.empty());
}

TEST_CASE("http3 server: after GOAWAY new requests are rejected, open ones served") {
  fixture fx;
  REQUIRE(fx.start());
  echo_path(fx);
  const stream_id a = fx.get("/a");
  REQUIRE(fx.run([&] { return fx.fin[a]; }));
  fx.server->shutdown();
  REQUIRE(fx.run([&] {
    const auto c = fx.server_stream(h3::stream_type::control);
    return c && fx.frames(*c, 1).size() == 2;
  }));
  const auto control = fx.frames(*fx.server_stream(h3::stream_type::control), 1);
  CHECK_EQ(control[1].type, h3::frame_type::goaway);
  std::uint64_t last = 0;
  CHECK(h3::read_integer_payload(control[1].payload, last));
  CHECK_EQ(last, a + 4);
  const stream_id b = fx.get("/b");
  REQUIRE(fx.run([&] { return fx.reset_code.count(b) != 0; }));
  CHECK_EQ(fx.reset_code[b], h3::code(h3::error_code::request_rejected));
}

TEST_CASE("http3 server: abandon resets the request with H3_REQUEST_CANCELLED") {
  fixture fx;
  REQUIRE(fx.start());
  fx.handler = [&](stream_id id) { fx.server->abandon(id); };
  const stream_id id = fx.get("/");
  REQUIRE(fx.run([&] { return fx.reset_code.count(id) != 0; }));
  CHECK_EQ(fx.reset_code[id], h3::code(h3::error_code::request_cancelled));
}

TEST_CASE(
    "http3 server: a client reset of a blocked request cancels its section (RFC 9204 4.4.2)") {
  fixture fx;
  REQUIRE(fx.start());
  std::byte setup[16];
  const std::size_t n = fx.enc->configure(setup, 4096, 16);
  fx.send(fx.encoder_stream, std::vector<std::byte>(setup, setup + n));
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  std::vector<std::byte> ins;
  const auto sec = fx.section(
      id, {{":method", "GET"}, {":scheme", "https"}, {":authority", "x"}, {":path", "/c"}}, &ins);
  fx.send(id, frame(h3::frame_type::headers, sec));
  fx.settle();
  REQUIRE(fx.server->statistics().blocked == 1u);
  (void)fx.net.client.reset_stream(id, h3::code(h3::error_code::request_cancelled));
  REQUIRE(fx.run([&] {
    const auto d = fx.server_stream(h3::stream_type::qpack_decoder);
    return d && fx.received[*d].size() > 1;
  }));
  const auto& d = fx.received[*fx.server_stream(h3::stream_type::qpack_decoder)];
  // Stream Cancellation: 01 and a 6-bit stream ID.
  std::byte expect[10];
  const std::size_t len = qp::decoder::stream_cancellation(expect, id);
  CHECK(std::vector<std::byte>(d.begin() + 1, d.end()) ==
        std::vector<std::byte>(expect, expect + len));
  CHECK(!fx.server->closed());
}

namespace {

// A heap that refuses its `refuse`th take (from 0) and no other, and counts what is out.
struct budget {
  std::size_t refuse = 0;
  std::size_t takes = 0;
  std::size_t out = 0;
};
void* budget_take(void* ctx, std::size_t bytes, std::size_t align) noexcept {
  auto& b = *static_cast<budget*>(ctx);
  if (b.takes++ == b.refuse)
    return nullptr;
  ++b.out;
  return vtr::alloc::default_take(nullptr, bytes, align);
}
void budget_give(void* ctx, void* block, std::size_t bytes, std::size_t align) noexcept {
  --static_cast<budget*>(ctx)->out;
  vtr::alloc::default_give(nullptr, block, bytes, align);
}

// What a POST over `heap` came to.
enum class refusal { closed, rejected, unanswered, unavailable, served };

refusal post_refusing(budget& heap) {
  fixture fx;
  fx.memory.take = budget_take;
  fx.memory.give = budget_give;
  fx.memory.ctx = &heap;
  fx.memory.keep_spare = false;
  bool responded = true;
  fx.handler = [&](stream_id id) { responded = fx.server->respond(id, 200, {}, text("ok")); };
  (void)fx.start();
  if (fx.server->closed()) {
    CHECK(fx.server->close_code() == h3::error_code::internal_error);
    return refusal::closed;
  }
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  fx.send(id, fx.headers(id, {{":method", "POST"},
                              {":scheme", "https"},
                              {":authority", "x"},
                              {":path", "/up"},
                              {"content-length", "3"}}));
  fx.send(id, frame(h3::frame_type::data, text("abc")), true);
  REQUIRE(fx.run([&] { return fx.fin[id] || fx.reset_code.count(id) || fx.server->closed(); }));
  CHECK(!fx.server->closed()); // past the tables, a refusal fails one stream at most
  if (fx.reset_code.count(id) != 0) {
    CHECK_EQ(fx.reset_code[id], h3::code(responded ? h3::error_code::request_rejected
                                                   : h3::error_code::internal_error));
    return responded ? refusal::rejected : refusal::unanswered;
  }
  const auto status = fx.read_response(id).status;
  CHECK(status == "503" || status == "200");
  return status == "503" ? refusal::unavailable : refusal::served;
}

} // namespace

TEST_CASE("http3 server: the heap refusing at each take is a close, a rejection or a 503") {
  // Each take a POST makes refused in turn, once: the tables (the connection closes with
  // H3_INTERNAL_ERROR), a stream's record (H3_REQUEST_REJECTED), the section, scratch or
  // arena (503), the response's buffers (respond false, the stream reset with
  // H3_INTERNAL_ERROR, the connection open); a take whose refusal only costs a retry, the
  // 200. It ends at the first run that took less than its refusal. Nothing leaks,
  // whichever refused.
  std::set<refusal> seen;
  for (std::size_t refuse = 0;; ++refuse) {
    REQUIRE(refuse < 64);
    budget heap{.refuse = refuse};
    seen.insert(post_refusing(heap));
    CHECK_EQ(heap.out, 0u);
    if (heap.takes <= refuse)
      break; // nothing was refused: every take has had its turn
  }
  CHECK(seen.count(refusal::closed) == 1);
  CHECK(seen.count(refusal::rejected) == 1);
  CHECK(seen.count(refusal::unavailable) == 1);
  CHECK(seen.count(refusal::unanswered) == 1);
  CHECK(seen.count(refusal::served) == 1);
}

TEST_CASE("http3 server: trailers the heap refuses are answered 503, never served without") {
  // Each take after the head and body arrived refused in turn, once: the trailer section's
  // gathering, its scratch and its copy into the arena (a value past the arena's first
  // block, so the copy takes a block of its own). Each is a 503, or the 200 with the
  // trailers whole; nothing leaks.
  const std::string big(12000, 'v');
  bool unavailable = false;
  for (std::size_t refuse = 0;; ++refuse) {
    REQUIRE(refuse < 64);
    budget heap{.refuse = ~std::size_t{0}};
    std::size_t trailers = 0;
    {
      fixture fx;
      fx.memory.take = budget_take;
      fx.memory.give = budget_give;
      fx.memory.ctx = &heap;
      fx.memory.keep_spare = false;
      fx.handler = [&](stream_id id) {
        trailers = fx.server->request_head(id)->trailers().size();
        (void)fx.server->respond(id, 200, {}, {}); // its buffers refused: the stream reset
      };
      REQUIRE(fx.start());
      const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
      fx.send(id, fx.headers(id, {{":method", "POST"},
                                  {":scheme", "https"},
                                  {":authority", "x"},
                                  {":path", "/up"}}));
      fx.send(id, frame(h3::frame_type::data, text("abc")));
      fx.settle();
      heap.refuse = heap.takes + refuse;
      fx.send(id, fx.headers(id, {{"x-big", big}}), true);
      REQUIRE(fx.run([&] { return fx.fin[id] || fx.reset_code.count(id) != 0; }));
      CHECK(!fx.server->closed());
      if (fx.reset_code.count(id) != 0) {
        CHECK_EQ(fx.reset_code[id], h3::code(h3::error_code::internal_error));
        CHECK_EQ(trailers, 1u); // offered whole: the response's buffers were refused
      } else {
        const auto status = fx.read_response(id).status;
        CHECK(status == "503" || status == "200");
        if (status == "200")
          CHECK_EQ(trailers, 1u);
        unavailable |= status == "503";
      }
    }
    CHECK_EQ(heap.out, 0u);
    if (heap.takes <= heap.refuse)
      break; // nothing was refused: every take has had its turn
  }
  CHECK(unavailable);
}

TEST_CASE("http3 server: ten requests over a lossy, reordering link, fixed seeds") {
  for (std::uint64_t seed : {3u, 7u, 11u}) {
    fixture fx({}, seed, qt::link_config{.loss = 0.1, .duplicate = 0.05, .reorder = 0.2});
    REQUIRE(fx.start());
    echo_path(fx);
    std::vector<stream_id> ids;
    for (int i = 0; i < 10; ++i)
      ids.push_back(fx.get("/r" + std::to_string(i)));
    REQUIRE(fx.run(
        [&] {
          for (stream_id id : ids)
            if (!fx.fin[id])
              return false;
          return true;
        },
        vtr::time::seconds(30)));
    for (int i = 0; i < 10; ++i) {
      // A response may reference entries whose encoder stream bytes are still in flight.
      fixture::response r;
      REQUIRE(fx.run([&] {
        r = fx.read_response(ids[static_cast<std::size_t>(i)]);
        return !r.blocked;
      }));
      CHECK_EQ(r.status, std::string("200"));
      CHECK_EQ(r.body, "/r" + std::to_string(i));
    }
    CHECK(!fx.server->closed());
    CHECK(!fx.net.stalled);
  }
}

TEST_CASE("http3 config: valid refuses what SETTINGS cannot carry, and the constructor panics") {
  const std::uint64_t past = vtr::quic::max_varint + 1;
  CHECK(h3::config{}.valid());
  CHECK(h3::config{.max_field_section_size = vtr::quic::max_varint / 4}.valid());
  CHECK(!h3::config{.max_field_section_size = 0}.valid());
  CHECK(!h3::config{.max_field_section_size = vtr::quic::max_varint / 4 + 1}.valid());
  CHECK(!h3::config{.qpack_max_table_capacity = past}.valid());
  CHECK(!h3::config{.qpack_blocked_streams = past}.valid());
  CHECK(h3::config{.qpack_blocked_streams = vtr::quic::max_varint}.valid());
  CHECK(!h3::config{.encoder_table_capacity = past}.valid());
  CHECK(!h3::config{.encoder_sections = ~std::size_t{0}}.valid());
  // A decoder backlog holds one instruction at least.
  CHECK(h3::config{.decoder_backlog = vtr::qpack::decoder::max_instruction_size}.valid());
  CHECK(!h3::config{.decoder_backlog = vtr::qpack::decoder::max_instruction_size - 1}.valid());
  qt::harness net;
  vtr::alloc::arena_memory memory;
  CHECK(vtr::testing::panics([&] {
    h3::server_connection bad(net.server, memory, h3::config{.max_field_section_size = 0});
  }));
}
