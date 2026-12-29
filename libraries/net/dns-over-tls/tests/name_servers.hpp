// Name servers that talk over streams, for the tests of the kept connections: each is a port of
// the test's own machine on a made_up_network, and what it does with a connection and a question
// is the test's to say. In the clear, so that a test sees every byte and thousands of runs take
// seconds; what TLS adds is in dns_over_tls_secure_test.cpp.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/coro/when_all.hpp>
#include <vtr/dns/kept_connections.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/dns/server_order.hpp>
#include <vtr/dns/testing/server.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/testing/testing.hpp>

namespace name_servers {
using namespace vtr;
using net::testing::made_up_network;
using time::duration;
using time::instant;
using time::milliseconds;
using time::seconds;

inline constexpr io::ipv4_address address = io::ipv4_address::from_octets(192, 0, 2, 7);
inline constexpr duration never = duration::max();

// What a server does with one question.
struct says {
  duration after{}; // `never`: nothing
  dns::testing::server_script::reply how = dns::testing::server_script::reply::answer;
  unsigned id_off_by = 0; // the answer is to another ID
  bool hangs_up = false;  // in the place of an answer
  std::size_t at_least{}; // the answer's bytes, with zeros after its end
};

// What it was asked.
struct question {
  std::string name;       // its first label
  std::size_t connection; // the server's, from 0
  instant at;
};

class name_server {
public:
  using stream = net::testing::made_up_stream;
  explicit name_server(made_up_network& on, std::uint16_t port)
      : net_(&on), at_(io::ipv6_address::loopback(), port), door_(on.listen(at_)) {
    on.loop().spawn(serve(*this));
  }
  [[nodiscard]] const io::ipv6_endpoint& at() const noexcept { return at_; }
  void ends() noexcept { closing_.request_cancel(); }

  std::function<says(const question&)> react = [](const question&) { return says{}; };
  std::set<std::size_t> dead;             // connections on which nothing is heard and nothing said
  bool reads_nothing = false;             // so that its clients' writes wait
  std::optional<unsigned> hangs_up_after; // so many answers on a connection
  std::vector<question> asked;
  std::size_t connections = 0;
  std::size_t open = 0;

private:
  struct one {
    stream line;
    std::size_t number;
    unsigned answers = 0;
    bool writes = false;
    std::vector<std::pair<std::vector<std::byte>, bool>> to_say; // and whether it then hangs up
  };
  static task<void> serve(name_server& self) {
    while (true) {
      auto next = co_await self.door_.accept(self.closing_.token());
      if (!next)
        co_return;
      ++self.open;
      auto line = std::make_shared<one>(std::move(*next), self.connections++);
      self.net_->loop().spawn(listen(self, std::move(line)));
    }
  }
  static task<void> listen(name_server& self, std::shared_ptr<one> line) {
    std::vector<std::byte> heard;
    std::array<std::byte, 700> room;
    const auto closing = self.closing_.token();
    if (self.reads_nothing)
      (void)co_await self.net_->loop().sleep_for(seconds(1'000'000), closing);
    while (true) {
      std::size_t size = 0;
      try {
        const auto got = co_await line->line.read(vtr::lease::borrow(room), closing);
        size = got.status ? *got.status : 0;
      } catch (const vtr::failure&) { // the client is gone, or this end hung up
      }
      if (size == 0)
        break;
      heard.insert(heard.end(), room.begin(), room.begin() + static_cast<std::ptrdiff_t>(size));
      while (!self.dead.contains(line->number) && heard.size() >= 2 &&
             heard.size() >= 2 + std::size_t{load_be16(heard.data())}) {
        const std::size_t length = load_be16(heard.data());
        take(self, line, std::span(heard).subspan(2, length));
        heard.erase(heard.begin(), heard.begin() + 2 + static_cast<std::ptrdiff_t>(length));
      }
    }
    line->line.close();
    --self.open;
  }
  static void take(name_server& self, const std::shared_ptr<one>& line,
                   std::span<const std::byte> message) {
    dns::reader read(message);
    const auto header = read.read_header();
    dns::reader::question of;
    REQUIRE(header && read.read_question(of));
    CHECK_EQ(message.size() % 128, 0u); // padded, as a question that nobody else reads
    self.asked.push_back(
        {std::string(reinterpret_cast<const char*>(of.qname.bytes) + 1, of.qname.bytes[0]),
         line->number, self.net_->loop().now()});
    const says how = self.react(self.asked.back());
    if (how.after == never)
      return;
    self.net_->loop().spawn(reply(self, line, how, header->id, of));
  }
  static task<void> reply(name_server& self, std::shared_ptr<one> line, says how, std::uint16_t id,
                          dns::reader::question of) {
    if (how.after > duration::zero())
      if (!co_await self.net_->loop().sleep_for(how.after, self.closing_.token()))
        co_return;
    std::vector<std::byte> out(600);
    dns::testing::server_script script;
    script.mode = how.how;
    script.any_other = address;
    std::size_t size = dns::testing::build_reply(
        script, static_cast<std::uint16_t>(id + how.id_off_by), of, std::span(out).subspan(2));
    if (size < how.at_least)
      out.resize(2 + (size = how.at_least));
    store_be16(out.data(), static_cast<std::uint16_t>(size));
    out.resize(how.hangs_up ? 0 : 2 + size);
    ++line->answers;
    const bool last =
        how.hangs_up || (self.hangs_up_after && line->answers == *self.hangs_up_after);
    line->to_say.emplace_back(std::move(out), last);
    if (std::exchange(line->writes, true))
      co_return; // another reply writes, and this one's after its own
    while (!line->to_say.empty()) {
      auto [bytes, ends] = std::move(line->to_say.front());
      line->to_say.erase(line->to_say.begin());
      try {
        if (!bytes.empty()) {
          auto lease = vtr::lease::borrow(bytes);
          lease.commit(static_cast<std::uint32_t>(bytes.size()));
          (void)co_await line->line.write(std::move(lease));
        }
      } catch (const vtr::failure&) { // the client is gone
        ends = true;
      }
      if (ends) {
        line->line.close();
        break;
      }
    }
    line->writes = false;
  }

  made_up_network* net_;
  io::ipv6_endpoint at_;
  net::testing::made_up_listener door_;
  io::cancel_source closing_;
};

// Opens connections in the clear, after `takes`, and counts those that it was asked for.
inline constexpr duration refused = duration(-1); // of `takes`: there is no way to the server
struct opener {
  using endpoint_type = io::ipv6_endpoint;
  using stream_type = net::testing::made_up_stream;
  task<stream_type> operator()(const io::ipv6_endpoint& to) {
    ++*tried;
    if (*takes == never)
      co_await std::suspend_always{};
    if (*takes == refused)
      raise<connection_failure>(errc::connection_refused);
    if (*takes > duration::zero())
      (void)co_await net->loop().sleep_for(*takes);
    auto made = co_await net->connect(to);
    co_return std::move(*made);
  }
  random::generator& random() noexcept { return *numbers; }
  made_up_network* net;
  random::generator* numbers;
  unsigned* tried;
  duration* takes;
};

// Of a lookup.
struct ending {
  std::optional<dns::status> code; // none while it runs
  duration took{};
  [[nodiscard]] bool found() const noexcept { return code == dns::status::ok; }
};

// A resolver over kept connections to one or two servers.
struct lab {
  using lines_type = dns::kept_connections<opener>;
  explicit lab(net::testing::made_up_config how = {})
      : net(how), first(net, 853), second(net, 854) {
    one_server();
  }
  void one_server() { names.set_servers(std::span(&first.at(), 1)); }
  void two_servers() { names.set_servers(std::array{first.at(), second.at()}); }

  auto sleep(duration time) { return net.loop().sleep_for(time); }
  static task<void> look(lab& in, std::string name, std::size_t at, duration most,
                         io::cancel_token stop) {
    const instant from = in.net.loop().now();
    const auto found = co_await in.names.resolve(name, dns::family::ipv4, most, stop);
    if (found.code == dns::status::ok)
      CHECK(found.v4(0) == address);
    in.ends[at] = {found.code, in.net.loop().now() - from};
  }
  // Starts a lookup, whose end is in `ends` at the same place.
  std::size_t start(std::string name, duration most = seconds(100), io::cancel_token stop = {}) {
    ends.push_back({});
    net.loop().spawn(look(*this, std::move(name), ends.size() - 1, most, stop));
    return ends.size() - 1;
  }
  task<ending> ask(std::string name, duration most = seconds(100)) {
    const std::size_t at = start(std::move(name), most);
    while (!ends[at].code)
      co_await sleep(milliseconds(1));
    co_return ends[at];
  }
  // Runs `work`, and then the servers' end.
  void run(task<void> work) {
    net::run(net, [&](auto&) { return play(*this, std::move(work)); });
  }
  static task<void> play(lab& in, task<void> work) {
    co_await std::move(work);
    in.first.ends();
    in.second.ends();
  }

  made_up_network net;
  name_server first, second;
  random::generator numbers{{3, 4}};
  unsigned tried = 0;
  duration takes{};
  lines_type lines{opener{&net, &numbers, &tried, &takes}, net.loop()};
  paged_buffer_pool<> buffers{512};
  dns::resolver<lines_type, exec::executor, 0, alloc::default_pool, dns::no_streams,
                dns::silent_last>
      names{lines, net.loop(), buffers, {.seed = {1, 2}}};
  std::vector<ending> ends;
};

} // namespace name_servers
