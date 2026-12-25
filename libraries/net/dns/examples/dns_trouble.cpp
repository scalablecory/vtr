// What a program gets from name servers that are silent, broken or hostile, and when.
#include "test_network.hpp"

#include <cstdio>
#include <cstring>
#include <vtr/dns/testing/server.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace dns = vtr::dns;
namespace io = vtr::io;
using vtr::time::milliseconds;

namespace {

const char* in_words(dns::status code) {
  switch (code) {
  case dns::status::ok:
    return "ok";
  case dns::status::no_such_name:
    return "no_such_name";
  case dns::status::no_data:
    return "no_data";
  case dns::status::server_failure:
    return "server_failure";
  case dns::status::timed_out:
    return "timed_out";
  case dns::status::no_servers:
    return "no_servers";
  case dns::status::bad_name:
    return "bad_name";
  case dns::status::no_resources:
    return "no_resources";
  case dns::status::canceled:
    return "canceled";
  case dns::status::local_name:
    return "local_name";
  }
  return "?";
}

enum class manner {
  honest,
  silent,
  failing,      // says that something is wrong with it
  cut_short,    // says that the answer does not fit in a packet
  garbage,      // sends bytes that are no DNS message
  forged_first, // five answers with a wrong ID before the right one, as from a stranger
  forging,      // answers with a wrong ID, one a millisecond, and never the right one
};

vtr::task<void> name_server(vtr::net::stack& host, manner how, io::cancel_token stop,
                            vtr::exec::executor& loop) {
  using reply = dns::testing::server_script::reply;
  dns::testing::server_script script;
  script.hosts[0] = {"www.example.com", io::ipv4_address::from_octets(192, 0, 2, 10)};
  script.hosts[1] = {"mail.example.com", io::ipv4_address::from_octets(192, 0, 2, 25)};
  script.mode = how == manner::failing     ? reply::server_failure
                : how == manner::cut_short ? reply::truncated
                                           : reply::answer;
  vtr::paged_buffer_pool<> buffers{2048};
  auto socket = host.udp_bind(dns::server_port);
  while (!stop.requested()) {
    const auto got = co_await socket.receive_from(buffers.try_acquire(), stop);
    if (!got.status)
      break;
    dns::reader query(got.buffer.bytes());
    const auto header = query.read_header();
    dns::reader::question question;
    if (how == manner::silent || !header || !query.read_question(question))
      continue;
    const int forged = how == manner::forged_first ? 5 : how == manner::forging ? 20'000 : 0;
    for (int i = 0; i <= forged && !stop.requested(); ++i) {
      if (how == manner::forging && i == forged)
        break;
      const auto id = static_cast<std::uint16_t>(header->id + forged - i); // the last is right
      vtr::lease out = buffers.try_acquire();
      std::size_t size = dns::testing::build_reply(script, id, question, out.spare());
      if (how == manner::garbage)
        std::memset(out.spare().data(), 0xff, size = 40);
      out.commit(static_cast<std::uint32_t>(size));
      (void)co_await socket.send_to(std::move(out), got.status->source, stop);
      (void)co_await loop.sleep_for(milliseconds(1));
    }
  }
}

// guide: look
vtr::task<void> look(const char* what, auto& resolver, test_network& t, io::cancel_token stop = {},
                     const char* name = "www.example.com") {
  const double start = t.seconds();
  const dns::result found = co_await resolver.resolve(name, dns::type_a, stop);
  std::printf("%-34s %-14s after %.1f s\n", what, in_words(found.code), t.seconds() - start);
}
// guide: end

bool one_server(const char* what, manner how) {
  test_network t;
  t.loop.spawn(name_server(*t.servers[0], how, t.stop.token(), t.loop));
  return t.net.run(look(what, t.resolver, t));
}

bool nobody(const char* what) {
  test_network t;
  t.use_servers(2);
  return t.net.run(look(what, t.resolver, t));
}

// The first server has `how`, the second is honest.
bool two_servers(const char* what, manner how) {
  test_network t;
  t.use_servers(2);
  t.loop.spawn(name_server(*t.servers[0], how, t.stop.token(), t.loop));
  t.loop.spawn(name_server(*t.servers[1], manner::honest, t.stop.token(), t.loop));
  return t.net.run(look(what, t.resolver, t)) &&
         t.net.run(look("  and the next name:", t.resolver, t, {}, "mail.example.com"));
}

bool no_buffer(const char* what) {
  test_network t;
  t.loop.spawn(name_server(*t.servers[0], manner::honest, t.stop.token(), t.loop));
  vtr::fixed_buffer_pool<2048, 1> one;
  const vtr::lease taken = one.try_acquire();
  test_network::resolver_type starved(t.sockets, t.loop, one, {.seed = vtr::random::key{1, 2}});
  const io::ipv4_endpoint server{vtr::net::testing::addr(2), dns::server_port};
  starved.set_servers(std::span(&server, 1));
  return t.net.run(look(what, starved, t));
}

bool given_up(const char* what) {
  test_network t;
  io::cancel_source stop;
  vtr::exec::executor::deadline limit(t.loop, stop, t.loop.now() + milliseconds(1500));
  return t.net.run(look(what, t.resolver, t, stop.token()));
}

} // namespace

int main() {
  bool ran = one_server("an honest server:", manner::honest);
  ran &= one_server("it says nothing:", manner::silent);
  ran &= one_server("it fails:", manner::failing);
  ran &= one_server("its answer is cut short:", manner::cut_short);
  ran &= one_server("it sends garbage:", manner::garbage);
  ran &= one_server("five forged answers, then its own:", manner::forged_first);
  ran &= one_server("a thousand forged ones a second:", manner::forging);
  ran &= nobody("two servers, both say nothing:");
  std::puts("with a second, honest server");
  ran &= two_servers("the first says nothing:", manner::silent);
  ran &= two_servers("the first fails:", manner::failing);
  ran &= two_servers("the first forges:", manner::forging);
  std::puts("on your side");
  ran &= no_buffer("no buffer is free:");
  ran &= given_up("you cancel after 1.5 s:");
  return ran ? 0 : 1;
}
