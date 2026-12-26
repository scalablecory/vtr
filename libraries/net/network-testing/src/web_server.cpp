// The web server of a test: its certificates, its requests and its answers.
#include <vtr/web/testing/server.hpp>

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <deque>
#include <optional>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/testing/detail/player.hpp>
#include <vtr/tls/testing/secure_peer.hpp>

namespace vtr::web::testing {

namespace {

using net::testing::step;
namespace parts = net::testing::detail;
constexpr std::int64_t day = 86400;

// What the server does to a request for `path`: these steps, whose bytes are the answer.
struct rule {
  std::string path;
  std::string answer; // head and body
  std::size_t head = 0;
  std::optional<std::vector<step>> plays; // in place of the answer
};

enum class certificate : std::uint8_t { good, expired, of_another, not_trusted };
enum class manner : std::uint8_t { whole, hangs, hangs_up, drips };

struct origin {
  bool secure;
  std::string host;
  std::uint16_t port;
};
origin split(std::string_view text) {
  origin out{.secure = text.starts_with("https://"), .host = {}, .port = 443};
  if (!out.secure) {
    out.port = 80;
    if (!text.starts_with("http://"))
      vtr::raise<vtr::invalid_argument>();
  }
  text.remove_prefix(out.secure ? 8 : 7);
  if (text.ends_with('/'))
    text.remove_suffix(1);
  const std::size_t bracket = text.starts_with('[') ? text.find(']') : std::string_view::npos;
  const std::size_t colon = text.find(':', bracket == std::string_view::npos ? 0 : bracket);
  if (colon != std::string_view::npos) {
    const std::string_view digits = text.substr(colon + 1);
    const auto got = std::from_chars(digits.data(), digits.data() + digits.size(), out.port);
    if (got.ec != std::errc{} || got.ptr != digits.data() + digits.size() || out.port == 0)
      vtr::raise<vtr::invalid_argument>();
    text = text.substr(0, colon);
  }
  if (bracket != std::string_view::npos)
    text = text.substr(1, bracket - 1);
  out.host = text;
  return out;
}

// Takes the first request out of `bytes`, once it is whole.
std::optional<request> next_request(std::string& bytes) {
  const std::size_t end = bytes.find("\r\n\r\n");
  if (end == std::string::npos)
    return std::nullopt;
  request out;
  out.head = bytes.substr(0, end + 4);
  std::size_t length = 0;
  for (std::size_t at = out.head.find("\r\n"); at < end; at = out.head.find("\r\n", at + 2)) {
    constexpr std::string_view name = "content-length:";
    const std::string_view line = std::string_view(out.head).substr(at + 2);
    if (!http::iequal(line.substr(0, name.size()), name))
      continue;
    const std::size_t digits = line.find_first_not_of(' ', name.size());
    std::from_chars(line.data() + digits, line.data() + line.size(), length);
  }
  if (bytes.size() < end + 4 + length)
    return std::nullopt;
  out.body = bytes.substr(end + 4, length);
  bytes.erase(0, end + 4 + length);
  const std::size_t space = out.head.find(' ');
  out.method = out.head.substr(0, space);
  out.target = out.head.substr(space + 1, out.head.find(' ', space + 1) - space - 1);
  return out;
}

std::string_view without_query(std::string_view target) {
  return target.substr(0, target.find('?'));
}

// secure_peer with the calls that parts::play makes.
struct secure_side {
  tls::testing::secure_peer<net::testing::made_up_stream>& peer;
  task<std::string> hear(io::cancel_token stop) { return peer.hear(stop); }
  task<bool> say(std::string_view text, io::cancel_token) {
    co_await peer.say(text);
    co_return true;
  }
  void reset() noexcept { peer.stream().abort(); }
};

// One connection.
struct call {
  parts::visit seen;
  std::string unread;          // what came and is no whole request yet
  std::function<void()> cut{}; // closes it, for the server's end
};

} // namespace

struct server::state final : parts::teller {
  state(net::testing::made_up_network& on, origin place)
      : network(on), net(on.state()), at(std::move(place)) {}

  void tell(std::string& out) const override {
    std::deque<parts::visit> visits;
    for (const call& each : calls)
      visits.push_back(each.seen);
    parts::tell_visits(out, at.host + ":" + std::to_string(at.port), visits);
  }

  const rule* find(std::string_view target) const {
    const auto by = [&](std::string_view path) -> const rule* {
      const auto found = std::ranges::find(rules, path, &rule::path);
      return found != rules.end() ? &*found : nullptr;
    };
    const rule* const exact = by(target);
    return exact != nullptr ? exact : by(without_query(target));
  }
  void put(rule made) {
    std::erase_if(rules, [&](const rule& each) { return each.path == made.path; });
    rules.push_back(std::move(made));
  }

  void open() {
    if (listening)
      return;
    door = net.open({machine->six != io::ipv6_address{} ? machine->six : machine->four, at.port},
                    machine);
    listening = true;
    ++running;
    (void)net.server_loop.spawn(serve(*this), "web::testing::server");
  }

  // What it does for one request, and whether it says nothing more after that.
  struct doing {
    std::vector<step> steps;
    bool then_silent = false;
  };
  doing for_request(const request& came) const {
    static const rule nothing = made("", {.status = 404, .fields = {}, .body = {}});
    const rule* const found = find(came.target);
    const rule& use = found != nullptr ? *found : nothing;
    if (use.plays)
      return {*use.plays};
    std::string bytes = came.method == "HEAD" ? use.answer.substr(0, use.head) : use.answer;
    switch (how) {
    case manner::whole:
      break;
    case manner::drips:
      return {{step::drips(std::move(bytes), pause)}};
    case manner::hangs:
      return {.steps = {step::says(bytes.substr(0, most))}, .then_silent = true};
    case manner::hangs_up:
      return {{step::says(bytes.substr(0, most)), step::hangs_up()}};
    }
    return {{step::says(std::move(bytes))}};
  }
  static rule made(std::string_view path, const reply& with) {
    rule out{.path = std::string(path), .answer = {}, .head = 0, .plays = {}};
    out.answer = "HTTP/1.1 " + std::to_string(with.status) + " " +
                 std::string(http::reason_phrase(static_cast<std::uint16_t>(with.status))) + "\r\n";
    for (const std::string& each : with.fields)
      out.answer += each + "\r\n";
    if (with.status != 204 && with.status != 304)
      out.answer += "Content-Length: " + std::to_string(with.body.size()) + "\r\n";
    out.answer += "\r\n";
    out.head = out.answer.size();
    out.answer += with.body;
    return out;
  }

  // Answers requests until the program, a step or `over` ends the connection.
  template <class Peer>
  static task<void> talk(state& self, Peer& peer, call& now) {
    const io::cancel_token stop = self.over.token();
    while (true) {
      now.seen.waits_for = "a request";
      std::optional<request> asked = next_request(now.unread);
      while (!asked) {
        const std::string more = co_await peer.hear(stop);
        if (more.empty())
          co_return;
        now.seen.heard += more;
        now.unread += more;
        asked = next_request(now.unread);
      }
      now.seen.waits_for.clear();
      now.seen.taken = now.seen.heard.size();
      const doing next = self.for_request(*asked);
      self.asked.push_back(*std::move(asked));
      const bool goes_on = co_await parts::play(self.net, peer, next.steps, now.seen, stop);
      if (!goes_on)
        co_return;
      if (next.then_silent) {
        co_await parts::listen_on(peer, now.seen, stop);
        co_return;
      }
    }
  }

  std::vector<std::byte> certificate_now(net::testing::test_authority& by) const {
    const std::int64_t now = net.unix_seconds();
    return by.issue(shows == certificate::of_another ? other_host : at.host,
                    now - (shows == certificate::expired ? 91 : 1) * day,
                    now + (shows == certificate::expired ? -1 : 90) * day);
  }

  static task<void> visit_plain(state& self, net::testing::made_up_stream stream, call& now) {
    parts::plain_peer peer{std::move(stream)};
    now.cut = [&peer] { peer.stream.abort(); };
    try {
      co_await talk(self, peer, now);
    } catch (const vtr::failure&) { // the program hung up
    }
    ended(self, now);
  }
  static task<void> visit_secure(state& self, net::testing::made_up_stream stream, call& now) {
    static constexpr std::string_view protocols[] = {"http/1.1"};
    std::optional<net::testing::test_authority> stranger;
    if (self.shows == certificate::not_trusted)
      stranger.emplace(~self.net.how.seed, "somebody else");
    net::testing::test_authority& by = stranger ? *stranger : self.net.authority();
    const std::vector<std::byte> own = self.certificate_now(by);
    const std::span<const std::byte> chain[] = {own};
    tls::testing::secure_peer peer(self.network, std::move(stream),
                                   {.chain = chain, .key = by.server_key(), .alpn = protocols});
    now.cut = [&peer] { peer.hang_up(); };
    try {
      now.seen.waits_for = "the handshake";
      const bool secure = co_await peer.greet(self.over.token());
      secure_side side{peer};
      if (secure)
        co_await talk(self, side, now);
    } catch (const vtr::failure&) { // the program hung up
    }
    now.cut = nullptr;
    co_await peer.quiet();
    ended(self, now);
  }
  static void ended(state& self, call& now) {
    now.cut = nullptr;
    now.seen.open = false;
    --self.running;
  }

  static task<void> serve(state& self) {
    while (true) {
      auto next = co_await self.door.accept();
      if (!next)
        break;
      ++self.running;
      call& now = self.calls.emplace_back();
      (void)self.net.server_loop.spawn(self.at.secure ? visit_secure(self, std::move(*next), now)
                                                      : visit_plain(self, std::move(*next), now),
                                       "web::testing::server");
    }
    --self.running;
  }

  net::testing::made_up_network& network;
  parts::network_state& net;
  origin at;
  const parts::host* machine = nullptr;
  net::testing::made_up_listener door;
  bool listening = false;
  std::vector<rule> rules;
  std::vector<request> asked;
  std::deque<call> calls; // each stays where it is
  io::cancel_source over;
  int running = 0; // tasks

  certificate shows = certificate::good;
  std::string other_host;
  manner how = manner::whole;
  std::size_t most = 0;   // manner::hangs and hangs_up
  time::duration pause{}; // manner::drips
};

server::server(net::testing::made_up_network& net, std::string_view origin)
    : state_(new state(net, split(origin))) {
  try {
    state_->machine = &state_->net.add(state_->at.host);
    state_->open();
    state_->net.tellers.push_back(state_);
  } catch (...) {
    delete state_;
    throw;
  }
}
server::~server() {
  state_->door.close();
  state_->over.request_cancel();
  for (call& each : state_->calls)
    if (each.cut)
      each.cut();
  state_->net.drive_until([this] { return state_->running == 0; });
  std::erase(state_->net.tellers, state_);
  delete state_;
}

void server::answer(std::string_view path, std::string_view body, int status) {
  answer(path, reply{.status = status, .fields = {}, .body = std::string(body)});
}
void server::answer(std::string_view path, reply with) { state_->put(state::made(path, with)); }
void server::plays(std::string_view path, std::initializer_list<step> steps) {
  state_->put({.path = std::string(path), .answer = {}, .head = 0, .plays = steps});
}

std::vector<request> server::requests() {
  state_->net.settle();
  return state_->asked;
}
std::size_t server::requests(std::string_view path) {
  state_->net.settle();
  return static_cast<std::size_t>(std::ranges::count_if(state_->asked, [&](const request& each) {
    return each.target == path || without_query(each.target) == path;
  }));
}

void server::certificate_expired() { state_->shows = certificate::expired; }
void server::certificate_of(std::string_view other_host) {
  state_->shows = certificate::of_another;
  state_->other_host = other_host;
}
void server::certificate_not_trusted() { state_->shows = certificate::not_trusted; }
void server::refuse_connections() {
  state_->door.close();
  state_->listening = false;
}
void server::hang_after(std::size_t bytes) {
  state_->how = manner::hangs;
  state_->most = bytes;
}
void server::hang_up_after(std::size_t bytes) {
  state_->how = manner::hangs_up;
  state_->most = bytes;
}
void server::drip(time::duration after_each) {
  state_->how = manner::drips;
  state_->pause = after_each;
}
void server::works_again() {
  state_->shows = certificate::good;
  state_->how = manner::whole;
  state_->open();
}

} // namespace vtr::web::testing
