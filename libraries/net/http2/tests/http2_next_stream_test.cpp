// connection::next_stream() against the plain way, which looks at every stream each time (RFC
// 9218): each run draws streams, priorities, what they have to send and both kinds of window from a
// seed, and after every step both must name the same stream.
//
// What the runs leave out: which priority a field or frame means (http2_priority_test), and what
// the server's loop does with the answer (http2_edges_test, http2_window_test).
#include "harness.hpp"
#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>
#include <vtr/sim/search.hpp>
#include <vtr/testing/testing.hpp>

namespace vtr::http2 {
// connection.hpp's friend: which kind has its turn at each urgency, and every stream that has a
// record.
struct connection_test_access {
  static bool incremental_is_next(const connection& c, unsigned urgency) {
    return ((c.prefer_incremental_ >> urgency) & 1u) != 0;
  }
  static std::vector<const stream_record*> streams(const connection& c) {
    std::vector<const stream_record*> all;
    c.streams_.for_each([&](const stream_record& s) { all.push_back(&s); });
    return all;
  }
};
} // namespace vtr::http2

namespace {

using namespace vtr;

constexpr std::uint32_t most = 24; // streams at once
using h2t::endpoint;
using streams_now = std::vector<const http2::stream_record*>;

// How often all runs together were where a mistake could show.
struct seen {
  std::uint64_t none = 0;       // nothing can go
  std::uint64_t both_kinds = 0; // the most urgent are of both kinds
  std::uint64_t many = 0;       // eight or more can go
  std::uint64_t only_ends = 0;  // the connection's window is shut, and an end can go
  std::uint64_t behind = 0;     // the same, behind a more urgent stream that waits for the window
  std::uint64_t runs = 0;
  std::uint64_t failed = 0; // runs that the connection ended for an error
};

// The plain way: every stream is asked whether it can send, and the best of each kind is kept.
std::uint32_t plain_next(const http2::connection& c, const streams_now& streams, seen& counts) {
  const http2::stream_record* in_order[8] = {};
  const http2::stream_record* in_turn[8] = {};
  unsigned top = 8, waiting = 8, can_go = 0;
  for (const http2::stream_record* const each : streams) {
    const http2::stream_record& s = *each;
    if (s.state != http2::stream_state::open && s.state != http2::stream_state::half_closed_remote)
      continue;
    const unsigned u = s.prio.urgency;
    if (s.pending > 0 && s.send_window > 0 && c.connection_send_window() <= 0)
      waiting = std::min(waiting, u);
    if (s.pending > 0 ? s.send_window <= 0 || c.connection_send_window() <= 0 : !s.want_end)
      continue;
    ++can_go;
    top = std::min(top, u);
    if (!s.prio.incremental) {
      if (in_order[u] == nullptr || s.id < in_order[u]->id)
        in_order[u] = &s;
    } else if (in_turn[u] == nullptr || s.served < in_turn[u]->served ||
               (s.served == in_turn[u]->served && s.id < in_turn[u]->id)) {
      in_turn[u] = &s;
    }
  }
  counts.none += top == 8;
  counts.many += can_go >= 8;
  if (top == 8)
    return 0;
  counts.only_ends += c.connection_send_window() <= 0;
  counts.behind += waiting < top;
  const bool both = in_order[top] != nullptr && in_turn[top] != nullptr;
  counts.both_kinds += both;
  if (both)
    return http2::connection_test_access::incremental_is_next(c, top) ? in_turn[top]->id
                                                                      : in_order[top]->id;
  return in_order[top] != nullptr ? in_order[top]->id : in_turn[top]->id;
}

struct run {
  sim::trial& checks;
  endpoint& is;
  h2t::peer client{};
  bool server = true;
  std::uint32_t next = 1;      // the stream that opens next
  std::uint32_t urgencies = 8; // how many of the eight this run uses
  std::vector<std::byte> out = std::vector<std::byte>(1 << 15);

  std::uint32_t upto(std::uint32_t n) { return static_cast<std::uint32_t>(checks.dice().below(n)); }
  bool one_in(std::uint32_t n) { return upto(n) == 0; }
  streams_now streams() { return http2::connection_test_access::streams(is.c); }
  // A stream that is open, 0 without one.
  std::uint32_t some() {
    const streams_now all = streams();
    for (int tries = 0; tries < 40 && !all.empty(); ++tries)
      if (const auto& s = *all[upto(static_cast<std::uint32_t>(all.size()))];
          s.state != http2::stream_state::idle_prioritized)
        return s.id;
    return 0;
  }
  std::string priority() {
    std::string value = "u=" + std::to_string(upto(urgencies));
    if (one_in(2))
      value += ", i";
    return value;
  }
  // A connection that is a client opens the stream itself.
  void asks(bool end) {
    const http::field request[] = {
        {":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {":authority", "x"}};
    std::uint32_t id = 0;
    if (is.c.write_request({request, {}, {}}, end, out, id))
      next = id + 2;
  }
  void opens() {
    if (is.c.active_streams() == most)
      return;
    if (!server)
      return asks(one_in(2));
    client.headers(next,
                   {{":method", "GET"},
                    {":scheme", "http"},
                    {":authority", "x"},
                    {":path", "/"},
                    {"priority", priority()}},
                   one_in(2));
    next += 2;
  }
  void prioritizes() {
    if (!server) { // which has no priorities from its server, and is sometimes told to go
      if (one_in(16))
        client.goaway(upto(next), http2::error_code::no_error);
      return;
    }
    // For one that has not begun it is an error past the limit on streams.
    const bool room = streams().size() + 1 < most;
    const std::uint32_t id = room && one_in(3) ? next : some();
    if (id != 0)
      client.priority_update(0, id, priority());
  }
  void has_to_send() {
    if (one_in(8)) // of a stream that has not begun nothing is kept, also if it has a place
      is.c.set_pending(next, 1000, true);
    const std::uint32_t id = some();
    if (id == 0)
      return;
    if (server && one_in(4)) {
      const http::field head[] = {{":status", "200"}};
      (void)is.c.write_headers(id, {head, {}, {}}, one_in(6), out);
    }
    is.c.set_pending(id, one_in(3) ? 0 : upto(4000), one_in(2));
  }
  // As an adapter does, now and then a stream whose turn it is not.
  void sends() {
    static const std::string body(4000, 'b');
    for (std::uint32_t i = upto(6); i != 0; --i) {
      const std::uint32_t id = one_in(8) ? some() : is.c.next_stream();
      const http2::stream_record* s = is.c.find(id);
      if (s == nullptr)
        return;
      // Seldom less than it has, or less room than that takes.
      const auto all = static_cast<std::uint32_t>(s->pending);
      const std::uint32_t size = one_in(4) ? upto(all + 1) : all;
      const std::size_t room = one_in(6) ? upto(200) : out.size();
      (void)is.c.write_data(id, std::as_bytes(std::span(body.data(), size)),
                            s->want_end && size == all, std::span(out).first(room));
      look();
    }
  }
  void ends_something() {
    const std::uint32_t id = some();
    if (id == 0)
      return;
    const http2::stream_record* s = is.c.find(id);
    if (one_in(3))
      client.rst(id, http2::error_code::cancel);
    else if (one_in(2))
      is.c.reset(id, http2::error_code::cancel);
    else if (s->state == http2::stream_state::half_closed_remote)
      return;
    else if (server)
      client.data(id, "x", true);
    else
      client.headers(id, {{":status", "200"}}, true);
  }
  void step() {
    switch (upto(12)) {
    case 0:
    case 1:
      return opens();
    case 2:
    case 3:
    case 4:
      return has_to_send();
    case 5:
    case 6:
      return sends();
    case 7:
      return client.settings(
          {{http2::setting_id::initial_window_size, one_in(3) ? 0 : upto(8000)}});
    case 8:
      if (one_in(2))
        client.window_update(0, 1 + upto(6000));
      return;
    case 9:
      if (const std::uint32_t id = some(); id != 0)
        client.window_update(id, 1 + upto(4000));
      return;
    case 10:
      return prioritizes();
    default:
      return ends_something();
    }
  }
  // One stream sends all that the connection's window allows, and ends.
  void uses_up_the_window() {
    static const std::vector<std::byte> body(http2::default_window);
    const std::uint32_t id = next;
    if (server) {
      client.get(id);
      next += 2;
    } else {
      asks(false);
    }
    client.window_update(id, http2::default_window);
    is.feed(client);
    is.c.set_pending(id, body.size(), true);
    for (std::size_t sent = 0; sent < body.size();) {
      const auto w = is.c.write_data(id, std::span(body).subspan(sent), true, out);
      checks.must(w.taken != 0, "the window lets it all go");
      sent += w.taken;
    }
  }
  seen* counts = nullptr;
  void look() {
    const streams_now all = streams();
    const std::uint32_t expected = plain_next(is.c, all, *counts), got = is.c.next_stream();
    checks.must(got == expected, "stream {} is next, not {}", expected, got);
    const auto open = std::ranges::count_if(all, [](const http2::stream_record* s) {
      return s->state != http2::stream_state::idle_prioritized;
    });
    checks.must(is.c.active_streams() == open, "{} streams are counted, {} open",
                is.c.active_streams(), open);
  }
};

void names_the_same(sim::trial& t, seen& counts) {
  const bool server = t.dice().below(4) != 0;
  http2::config c = endpoint::make(server ? http2::role::server : http2::role::client);
  c.reset_budget = c.control_frame_budget = 100'000; // the client does more than an honest one
  c.max_concurrent_streams = most;
  const auto is = std::make_unique<endpoint>(c);
  const auto r = std::make_unique<run>(t, *is);
  r->counts = &counts;
  if (t.dice().below(2) == 0)
    r->urgencies = 1 + r->upto(2); // many of one urgency
  r->server = server;
  if (server)
    r->client.preface();
  r->client.settings({{http2::setting_id::initial_window_size, r->upto(5000)}});
  is->feed(r->client);
  if (r->one_in(2))
    r->uses_up_the_window();
  for (int i = 0; i < 400 && !is->c.failed(); ++i) {
    r->step();
    r->look(); // before the frames of the step are read, and after
    is->feed(r->client);
    r->look();
    (void)is->c.write_control(r->out);
  }
  ++counts.runs;
  counts.failed += is->c.failed();
}

} // namespace

TEST_CASE("h2 next_stream: whatever comes, it names the stream that a look at all of them finds") {
  seen counts;
  CHECK(sim::search(1500, names_the_same, std::ref(counts)));
  CHECK(counts.none > 1000);
  CHECK(counts.both_kinds > 1000);
  CHECK(counts.many > 1000);
  CHECK(counts.only_ends > 1000);
  CHECK(counts.behind > 1000);
  CHECK(counts.failed < counts.runs / 20);
}
