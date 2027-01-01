// Two net::machines on the office's cable, a server's and its client's, each with a card that
// keeps what its machine sends: for counting packets and what is in them.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/endian.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/error.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/net_config/testing/office_board.hpp>
#include <vtr/net_config/testing/pluggable_card.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/time/time.hpp>

namespace two_machines {

using namespace vtr;

// What a machine gave to its card since `forget`.
struct sent_notes {
  std::vector<std::byte> bytes;       // what the TCP segments carried, one after the other
  std::vector<std::size_t> segments;  // the size of each that carried something
  std::vector<std::size_t> datagrams; // the size of each UDP datagram
  std::size_t on_wire = 0;            // `bytes` with every head around them, Ethernet's too
  std::uint64_t told = 0;             // how often the card was told of frames
  // Segments that began with bytes sent before, which are in none of the above but `told`:
  // tail loss probes (RFC 8985 7.2). One goes two round trips after the last segment, when several
  // short ones are out, and the peer delays its acknowledgment of them for longer.
  std::size_t repeated = 0;
  std::size_t loses = 0;              // which of `segments` never arrives, counted from 1; 0: none
  std::optional<time::instant> first; // when the first of `segments` and `datagrams` went
  void forget() { *this = {}; }

  // Of an IPv4 frame. One frame is one segment: this card cuts none.
  void take(std::span<const std::byte> frame) {
    constexpr std::size_t ethernet = 14;
    if (frame.size() < ethernet + 20 || load_be16(frame.data() + 12) != 0x0800)
      return;
    const auto packet = frame.subspan(ethernet);
    const auto head = (std::to_integer<std::size_t>(packet[0]) & 15) * 4;
    const auto inside = packet.first(load_be16(packet.data() + 2)).subspan(head);
    const auto protocol = std::to_integer<unsigned>(packet[9]);
    if (protocol == 17)
      datagrams.push_back(inside.size() - 8);
    if (protocol != 6)
      return;
    const auto carried = inside.subspan((std::to_integer<std::size_t>(inside[12]) >> 4) * 4);
    if (carried.empty())
      return;
    const std::uint32_t from = load_be32(inside.data() + 4);
    if (!segments.empty() && static_cast<std::int32_t>(from - next_) < 0) {
      ++repeated;
      return;
    }
    next_ = from + static_cast<std::uint32_t>(carried.size());
    segments.push_back(carried.size());
    on_wire += frame.size();
    bytes.insert(bytes.end(), carried.begin(), carried.end());
  }

private:
  std::uint32_t next_ = 0; // the sequence number behind the last of `segments`
};

class noting_card : public net::testing::pluggable_card {
public:
  noting_card(const net::testing::pluggable_card& card, sent_notes& notes,
              net::testing::office& at) noexcept
      : pluggable_card(card), notes_(&notes), office_(&at) {}
  // Each frame is told of by itself, as today's drivers do (decision 0293 item 15).
  auto try_transmit(lease given) {
    const std::size_t segments = notes_->segments.size();
    notes_->take(given.bytes());
    ++notes_->told;
    if (!notes_->first && notes_->segments.size() + notes_->datagrams.size() != 0)
      notes_->first = office_->network.w.now();
    if (notes_->segments.size() > segments && notes_->segments.size() == notes_->loses)
      given.bytes()[0] ^= std::byte{2}; // to nobody's address: lost on the cable
    return pluggable_card::try_transmit(std::move(given));
  }

private:
  sent_notes* notes_;
  net::testing::office* office_; // whose clock it is
};

class noting_board : public net::testing::office_board {
public:
  using card_type = noting_card;
  noting_board(net::testing::office& at, std::uint8_t number)
      : office_board(at, number), at_(&at) {}
  noting_card make_card(buffer_pool& frames) noexcept {
    return {office_board::make_card(frames), sent, *at_};
  }
  sent_notes sent;

private:
  net::testing::office* at_;
};

using machine = net::machine<noting_card>;

// The server's computer, whose loop drives the client's too: one thread, and the same order in
// each run.
class leading_board : public noting_board {
public:
  using noting_board::noting_board;
  machine* other = nullptr;

  bool poll() noexcept {
    bool progress = noting_board::poll();
    if (other != nullptr) {
      progress |= other->loop().fire_timers() > 0;
      progress |= other->loop().run_ready(64) > 0;
      progress |= other->poll();
    }
    return progress;
  }
  void wait(time::instant deadline) noexcept {
    if (other == nullptr)
      return noting_board::wait(deadline);
    if (!other->loop().has_ready())
      other->wait(std::min(deadline, other->loop().next_timer()));
  }
};

struct pair {
  net::testing::office office{1};
  leading_board at_server{office, 200};
  noting_board at_client{office, 201};
  machine server{at_server, {.limits = {.connections = 128}}};
  machine client{at_client, {.limits = {.connections = 128}}};

  // `serve` goes on until `stop`, on the server's machine; `ask` runs on the client's when
  // both have addresses, and everything ends after it.
  void run(task<void> serve, task<void> ask) {
    at_server.other = &client;
    net::run(server, [&](machine&) { return play(*this, std::move(serve), std::move(ask)); });
    at_server.other = nullptr;
  }
  // Until everything that is under way on the cable has come, and each delayed acknowledgment.
  task<void> settle() { co_await client.loop().sleep_for(time::seconds(2)); }
  void forget() {
    at_server.sent.forget();
    at_client.sent.forget();
  }
  [[nodiscard]] io::ipv6_address server_address() const {
    const auto own = server.own_address();
    REQUIRE(own.has_value());
    return *own;
  }

  io::cancel_source stop;

private:
  static task<void> play(pair& on, task<void> serve, task<void> ask) {
    on.server.loop().spawn(std::move(serve));
    (void)co_await on.server.loop().sleep_for(time::seconds(15));
    ++on.office.dhcp.next.value; // which offers the same address until told of another
    on.client.start();
    (void)co_await on.server.loop().sleep_for(time::seconds(15));
    on.client.loop().spawn(ask_then_say(on, std::move(ask)));
    while (!on.asked_)
      (void)co_await on.server.loop().sleep_for(time::milliseconds(100));
    on.stop.request_cancel();
    on.client.leave();
    while (!on.client.has_left())
      (void)co_await on.server.loop().sleep_for(time::milliseconds(100));
  }
  static task<void> ask_then_say(pair& on, task<void> ask) {
    try {
      co_await std::move(ask);
    } catch (const std::exception& thrown) {
      std::printf("the client threw: %s\n", thrown.what());
      CHECK(false);
    }
    on.asked_ = true;
  }

  bool asked_ = false; // `ask` has ended
};

} // namespace two_machines
