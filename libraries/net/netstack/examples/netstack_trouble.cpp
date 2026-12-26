// What a program sees when something goes wrong on the network, and how long it takes to see it:
// a laptop tries things that fail, against a board on the same cable. The clock is a number, so
// an hour of waiting takes no time.
#include <cstdio>
#include <string_view>
#include <vector>
#include <vtr/exec/when_all.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace exec = vtr::exec;
namespace io = vtr::io;
namespace net = vtr::net;

namespace {

struct office {
  net::testing::sim_network network;
  net::stack& board = network.add_host(2).net; // 10.0.0.2, listens on port 80
  net::stack& laptop = [this]() -> net::stack& {
    network.limits.connections = 2; // the laptop's own table: two connections at once
    return network.add_host(9).net; // 10.0.0.9, no router
  }();
  exec::executor& loop = network.ex;
  vtr::paged_buffer_pool<> buffers{2048};
  const io::ipv4_address board_address = board.interface().address;
  const io::ipv4_address nobody = io::ipv4_address::from_octets(10, 0, 0, 77);
};

void show(office& o, vtr::time::instant began, std::string_view what, std::string_view seen) {
  std::printf("%-34.*s %-26.*s after %.0f s\n", static_cast<int>(what.size()), what.data(),
              static_cast<int>(seen.size()), seen.data(),
              static_cast<double>((o.loop.now() - began).ns) / 1e9);
}

// guide: connect
// Opening a connection: a refusal or a timeout is thrown as a connection_failure (so is
// a stack with no address of its own); a full table or no free port is a value, at once.
vtr::task<void> try_connect(office& o, std::string_view what, io::ipv4_endpoint to) {
  const auto began = o.loop.now();
  std::string_view seen;
  try {
    auto connected = co_await o.laptop.tcp_connect(to);
    seen = connected ? "connected" : io::to_string(connected.error());
  } catch (const vtr::connection_failure& failed) {
    seen = failed.what();
  }
  show(o, began, what, seen);
}
// guide: end

// The board's side: takes connections and keeps them, reading nothing, until `stop`.
vtr::task<void> hold(net::stack& board, io::cancel_token stop) {
  net::tcp_listener door = board.tcp_listen(80);
  std::vector<net::tcp_stream> held;
  while (true) {
    auto guest = co_await door.accept(stop);
    if (guest)
      held.push_back(std::move(*guest)); // as many as the board's table holds
    else if (guest.error() != io::error::connection_aborted)
      co_return; // stopped, or the listener closed
  }
}

vtr::task<void> listen_twice(office& o) {
  const auto began = o.loop.now();
  try {
    net::tcp_listener again = o.board.tcp_listen(80);
    show(o, began, "a second listener on port 80", "listening");
  } catch (const vtr::state_conflict& failed) {
    show(o, began, "a second listener on port 80", failed.what());
  }
  co_return;
}

// guide: full
// The laptop's table holds two connections; the third is refused at once, not waited for.
vtr::task<void> third_connection(office& o) {
  auto first = co_await o.laptop.tcp_connect({o.board_address, 80});
  auto second = co_await o.laptop.tcp_connect({o.board_address, 80});
  co_await try_connect(o, "a third connection, two open", {o.board_address, 80});
}
// guide: end

// guide: udp
// A question over UDP to a port where nobody answers: the board says so (ICMP), and a
// connected socket hears it on its next receive.
vtr::task<void> udp_to_nobody(office& o) {
  const auto began = o.loop.now();
  net::udp_socket asker = o.laptop.udp_connect({o.board_address, 53});
  vtr::lease question = o.buffers.try_acquire();
  if (question.empty())
    co_return; // out of memory
  question.append("who?");
  const auto sent = co_await asker.send_to(std::move(question), {o.board_address, 53});
  if (!sent.status) { // no buffer space, or a refusal heard before
    show(o, began, "a UDP question to a closed port", io::to_string(sent.status.error()));
    co_return;
  }
  io::cancel_source late;
  const exec::executor::deadline limit(o.loop, late, o.loop.now() + vtr::time::seconds(2));
  const auto answer = co_await asker.receive_from(o.buffers.try_acquire(), late.token());
  show(o, began, "a UDP question to a closed port",
       answer.status ? "an answer" : io::to_string(answer.status.error()));
}

// A ping to an address nobody has ends when the stack stops asking who has it; one that a
// host gets but does not answer ends only with its token: here a deadline of ten seconds.
vtr::task<void> ping_nobody(office& o) {
  const auto began = o.loop.now();
  io::cancel_source late;
  const exec::executor::deadline limit(o.loop, late, o.loop.now() + vtr::time::seconds(10));
  const auto reply = co_await o.laptop.ping(o.nobody, 1, 1, o.buffers.try_acquire(), late.token());
  show(o, began, "a ping to an address nobody has",
       reply.status ? "a reply" : io::to_string(reply.status.error()));
}
// guide: end

// guide: silent
// The cable is cut while the laptop waits. With nothing of its own to send, TCP notices
// nothing: a read needs a deadline of the program's. With data under way, TCP gives up.
vtr::task<void> cut_while(office& o, std::string_view what, bool writing) {
  auto connected = co_await o.laptop.tcp_connect({o.board_address, 80});
  if (!connected)
    co_return;
  net::tcp_stream link = std::move(*connected);
  o.network.seg.config().loss = 1.0; // every frame lost from now on
  const auto began = o.loop.now();
  io::cancel_source late;
  const exec::executor::deadline limit(o.loop, late, o.loop.now() + vtr::time::seconds(3600));
  std::string_view seen;
  try {
    if (writing) {
      vtr::lease data = o.buffers.try_acquire();
      if (data.empty())
        co_return; // out of memory
      data.append("this never arrives");
      (void)co_await io::write_all(link, std::move(data), late.token(), io::write_option::flush);
    }
    vtr::lease room = o.buffers.try_acquire();
    if (room.empty())
      co_return; // out of memory
    const auto got = co_await link.read(std::move(room), late.token());
    seen = got.status ? "data" : io::to_string(got.status.error());
  } catch (const vtr::connection_failure& failed) {
    seen = failed.what();
  }
  show(o, began, what, seen);
  o.network.seg.config().loss = 0.0;
  link.abort(); // the board never hears of it: the cable was cut
}
// guide: end

vtr::task<void> everything(office& o, io::cancel_source& stop) {
  co_await try_connect(o, "nobody listens on the port", {o.board_address, 81});
  co_await try_connect(o, "nobody has the address", {o.nobody, 80});
  co_await try_connect(o, "an address beyond the cable",
                       {io::ipv4_address::from_octets(192, 0, 2, 1), 80});
  co_await listen_twice(o);
  co_await third_connection(o);
  co_await udp_to_nobody(o);
  co_await ping_nobody(o);
  co_await cut_while(o, "cut, the laptop waiting to read", false);
  co_await cut_while(o, "cut, the laptop sending", true);
  stop.request_cancel();
}

vtr::task<void> run(office& o) {
  io::cancel_source stop;
  co_await exec::when_all(stop, hold(o.board, stop.token()), everything(o, stop));
}

} // namespace

int main() {
  office o;
  return o.network.run(run(o), vtr::time::seconds(86'400)) ? 0 : 1;
}
