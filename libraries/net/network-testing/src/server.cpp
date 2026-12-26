// The server that plays its steps.
#include <vtr/net/testing/server.hpp>

#include <algorithm>
#include <deque>
#include <utility>
#include <vtr/io/cancel.hpp>
#include <vtr/net/testing/detail/player.hpp>

namespace vtr::net::testing {

namespace detail {

std::string quoted(std::string_view text) {
  std::string out = "\"";
  for (const char each : text.substr(0, 40)) {
    if (each == '\n')
      out += "\\n";
    else if (each == '\r')
      out += "\\r";
    else if (each == '"' || each == '\\')
      (out += '\\') += each;
    else
      out += each >= ' ' && each <= '~' ? each : '?';
  }
  return out + (text.size() > 40 ? "...\"" : "\"");
}

void tell_visits(std::string& out, const std::string& who, const std::deque<visit>& visits) {
  bool any = false;
  for (const visit& each : visits) {
    if (!each.open)
      continue;
    any = true;
    out += "; " + who + " has a connection, heard " + std::to_string(each.heard.size()) +
           (each.heard.size() == 1 ? " byte, and " : " bytes, and ") +
           (each.waits_for.empty() ? "says nothing more" : "waits for " + each.waits_for);
  }
  if (!any)
    out += "; " + who + " has no connection";
}

} // namespace detail

struct server::state final : detail::teller {
  explicit state(made_up_network& on) : net(on.state()) {}

  void tell(std::string& out) const override { detail::tell_visits(out, name, visits); }

  static task<void> visit(state& self, made_up_stream stream, detail::visit& now) {
    detail::plain_peer peer{std::move(stream)};
    try {
      const bool goes_on =
          co_await detail::play(self.net, peer, self.steps, now, self.over.token());
      if (goes_on)
        co_await detail::listen_on(peer, now, self.over.token());
    } catch (const vtr::connection_failure&) { // the program reset it
    }
    now.open = false;
    peer.stream.close();
    --self.running;
  }
  static task<void> serve(state& self) {
    while (true) {
      auto next = co_await self.door.accept(self.over.token());
      if (!next)
        break;
      ++self.running;
      (void)self.net.server_loop.spawn(visit(self, std::move(*next), self.visits.emplace_back()),
                                       "net::testing::server");
    }
    --self.running;
  }

  detail::network_state& net;
  std::string name; // "lab.example:7000"
  made_up_listener door;
  std::vector<step> steps;
  std::deque<detail::visit> visits; // each stays where it is
  io::cancel_source over;
  int running = 0; // tasks
};

server::server(made_up_network& net, std::string_view host, std::uint16_t port,
               std::initializer_list<step> steps)
    : state_(new state(net)) {
  try {
    detail::network_state& on = state_->net;
    const detail::host& machine = on.add(host);
    state_->name = machine.name + ":" + std::to_string(port);
    state_->steps = steps;
    state_->door = on.open({machine.six, port}, &machine);
    ++state_->running;
    (void)on.server_loop.spawn(state::serve(*state_), "net::testing::server");
    on.tellers.push_back(state_);
  } catch (...) {
    delete state_;
    throw;
  }
}
server::~server() {
  state_->over.request_cancel();
  state_->net.drive_until([this] { return state_->running == 0; });
  std::erase(state_->net.tellers, state_);
  delete state_;
}

void server::plays(std::initializer_list<step> steps) { state_->steps = steps; }
std::size_t server::connections() {
  state_->net.settle();
  return state_->visits.size();
}
std::string server::heard() {
  const std::size_t count = connections();
  return count != 0 ? state_->visits[count - 1].heard : std::string();
}
std::string server::heard(std::size_t connection) {
  return connection < connections() ? state_->visits[connection].heard : std::string();
}

} // namespace vtr::net::testing
