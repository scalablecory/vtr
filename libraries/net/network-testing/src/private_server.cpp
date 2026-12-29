// The private name server: its connections, each a task of the network's own loop, and what it
// answers.
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/dns/testing/private_server.hpp>
#include <vtr/dns/testing/server.hpp>
#include <vtr/net/testing/detail/network_state.hpp>
#include <vtr/net/testing/test_authority.hpp>
#include <vtr/tls/testing/secure_peer.hpp>

namespace vtr::dns::testing {

struct private_server::state {
  using peer_type = tls::testing::secure_peer<net::testing::made_up_stream>;

  state(net::testing::made_up_network& on, std::string_view called) : net(&on), name(called) {}

  std::vector<std::byte> certificate() {
    if (!own_certificate.empty())
      return own_certificate;
    constexpr std::int64_t day = 86400;
    const std::int64_t now = net->state().unix_seconds();
    return authority().issue(name, now + (until - 90) * day, now + until * day);
  }
  net::testing::test_authority& authority() { return own ? *own : net->state().authority(); }

  static task<void> serve(state& self);
  static task<void> visit(state& self, net::testing::made_up_stream below, std::size_t number);
  static task<void> talk(state& self, peer_type& peer);
  static task<std::string> answer_to(state& self, std::string question);

  net::testing::made_up_network* net;
  std::string name; // in its certificate
  std::int64_t until = 60;
  std::optional<net::testing::test_authority> own; // once it makes its own certificate
  std::vector<std::byte> own_certificate;
  net::testing::made_up_listener door;
  std::vector<std::string> asked;
  std::vector<peer_type*> peers; // null once it has ended
  io::cancel_source over;
  bool silent = false, fails = false, nonsense = false;
  time::duration wait{};
  std::size_t running = 0; // its tasks: the one at the door, and one for each connection
};

task<void> private_server::state::serve(state& self) {
  while (true) {
    auto next = co_await self.door.accept();
    if (!next)
      break;
    ++self.running;
    self.peers.push_back(nullptr);
    (void)self.net->state().server_loop.spawn(visit(self, std::move(*next), self.peers.size() - 1),
                                              "private_server");
  }
  --self.running;
}

task<void> private_server::state::visit(state& self, net::testing::made_up_stream below,
                                        std::size_t number) {
  const std::vector<std::byte> own = self.certificate();
  const std::span<const std::byte> chain[] = {own};
  peer_type peer(*self.net, std::move(below),
                 {.chain = chain, .key = self.authority().server_key()});
  self.peers[number] = &peer;
  try {
    const bool secure = co_await peer.greet(self.over.token());
    if (secure)
      co_await talk(self, peer);
  } catch (const vtr::failure&) { // NOLINT(bugprone-empty-catch): the program hung up
  }
  self.peers[number] = nullptr;
  co_await peer.quiet();
  --self.running;
}

task<void> private_server::state::talk(state& self, peer_type& peer) {
  std::string heard;
  while (true) {
    const std::string more = co_await peer.hear(self.over.token());
    if (more.empty())
      co_return;
    heard += more;
    while (true) {
      const auto bytes = std::as_bytes(std::span(heard));
      if (bytes.size() < 2 || bytes.size() < 2u + load_be16(bytes.data()))
        break;
      const std::size_t whole = 2u + load_be16(bytes.data());
      const std::string answer = co_await answer_to(self, heard.substr(2, whole - 2));
      heard.erase(0, whole);
      if (!answer.empty())
        co_await peer.say(answer);
    }
  }
}

namespace {

std::string text_of(const dns::name& of) {
  std::string out;
  const auto* const bytes = reinterpret_cast<const char*>(of.bytes);
  for (std::size_t at = 0; at < of.size && bytes[at] != 0;
       at += 1 + static_cast<unsigned char>(bytes[at])) {
    if (!out.empty())
      out += '.';
    out.append(bytes + at + 1, static_cast<unsigned char>(bytes[at]));
  }
  return out;
}

} // namespace

task<std::string> private_server::state::answer_to(state& self, std::string question) {
  reader read(std::as_bytes(std::span(question)));
  const auto header = read.read_header();
  reader::question of;
  if (!header || !read.read_question(of))
    co_return "";
  const std::string host = text_of(of.qname);
  self.asked.push_back(host);
  if (self.silent)
    co_return "";
  if (self.nonsense)
    co_return std::string("\0\x05hello", 7);
  if (self.wait > time::duration::zero())
    (void)co_await self.net->state().server_loop.sleep_for(self.wait, self.over.token());
  // Not by the network's resolver: that is what is asked in the clear.
  const auto* const known = self.net->state().find(host);
  server_script script;
  script.negative_ttl = 60;
  if (known != nullptr) {
    script.hosts[0].name = host.c_str();
    script.hosts[0].address6 = known->six;
    script.hosts[1].name = host.c_str();
    script.hosts[1].address = known->four.v4();
  }
  if (self.fails)
    script.mode = server_script::reply::server_failure;
  std::array<std::byte, 600> room;
  const std::size_t size = build_reply(script, header->id, of, std::span(room).subspan(2));
  store_be16(room.data(), static_cast<std::uint16_t>(size));
  co_return std::string(reinterpret_cast<const char*>(room.data()), 2 + size);
}

private_server::private_server(net::testing::made_up_network& net, std::string_view address,
                               std::string_view name)
    : state_(nullptr) {
  auto made = std::make_unique<state>(net, name);
  const auto& machine = net.state().add(address);
  const auto at = machine.six != io::ipv6_address{} ? machine.six : machine.four;
  made->door = net.state().open({at, 853}, &machine);
  made->running = 1;
  state_ = made.release();
  (void)net.state().server_loop.spawn(state::serve(*state_), "private_server");
}

private_server::~private_server() {
  state_->door.close();
  state_->over.request_cancel();
  for (auto* const each : state_->peers)
    if (each != nullptr)
      each->hang_up();
  state_->net->state().drive_until([this] { return state_->running == 0; });
  delete state_;
}

void private_server::certificate_of(std::string_view name) { state_->name = name; }
void private_server::certificate_until(int days) { state_->until = days; }
std::vector<std::byte> private_server::makes_its_own() {
  state_->own_certificate.clear();
  state_->own.emplace(99, "itself");
  return state_->own_certificate = state_->certificate();
}
void private_server::silent(bool now) noexcept { state_->silent = now; }
void private_server::fails(bool now) noexcept { state_->fails = now; }
void private_server::talks_nonsense() noexcept { state_->nonsense = true; }
void private_server::answers_after(time::duration wait) noexcept { state_->wait = wait; }

const std::vector<std::string>& private_server::asked() const noexcept { return state_->asked; }
std::size_t private_server::connections() const noexcept { return state_->peers.size(); }
std::size_t private_server::open() const noexcept { return state_->running - 1; }

} // namespace vtr::dns::testing
