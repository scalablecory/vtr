// The network card as each core of a machine has it (crew.hpp): on core 0 the card itself, and on
// the others the way to core 0. One type for all of them, so that net::machine<core_card<Card>> is
// one type too, and a program that every core runs is compiled once.
//
// And a machine's address as each core has it: on core 0 the object that asks for it, on the others
// what core 0 has told.
#pragma once

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/error.hpp>
#include <vtr/net/known_frame.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/net/steering.hpp>
#include <vtr/net_config/address_state.hpp>
#include <vtr/net_config/any_address6.hpp>
#include <vtr/net_config/detail/card_shares.hpp>
#include <vtr/net_config/detail/crew.hpp>
#include <vtr/net_config/detail/crew_lanes.hpp>
#include <vtr/net_config/detail/received_frame.hpp>
#include <vtr/net_config/leased_address.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::detail {

template <class Real, class Config>
class core_address; // below

// What a core has of a card with a queue for each core (crew_lanes.hpp): nothing of another card.
template <class Card>
struct lane_part {};
template <spreading_card Card>
struct lane_part<Card> {
  typename Card::lane_type* lane = nullptr; // this core's, which is not 0
  lease space;                              // for the next frame from it
  time::instant again{};    // it waits for a buffer until then; else the start of time
  std::uint64_t starts = 0; // core 0's: the card's, when it last told the ways
};

// See the top of this file. It belongs to its core.
template <counting_card Card>
class core_card {
  static constexpr std::size_t at_a_time = 64; // frames, between two looks at the timers
  static constexpr bool spreading = spreading_card<Card>;

public:
  using whole_type = Card; // which all cores have together
  using crew_type = crew_for<Card>;
  // net::machine's addresses on such a card (machine.hpp, sharing_card).
  using shared_ipv4 = core_address<leased_address, leased_address_config>;
  using shared_ipv6 = core_address<any_address6, any_address6_config>;
  // As the card's own (machine.hpp: changing_card, knowing_card).
  static constexpr bool mac_may_change = [] {
    if constexpr (requires { Card::mac_may_change; })
      return Card::mac_may_change;
    else
      return false;
  }();
  [[nodiscard]] static auto crypto_features() noexcept
    requires requires { Card::crypto_features(); }
  {
    return Card::crypto_features();
  }

  // Core 0's, from its board. Throws: what that does.
  template <class Board>
  core_card(crew_type& all, Board& board, buffer_pool& frames)
      : all_(&all), card_(std::in_place, made_by<Board>{&board, &frames}) {}
  // Another core's.
  core_card(crew_type& all, std::size_t core) noexcept
      : all_(&all), core_(core), told_{.mac = all.told().mac} {}
  // Another core's, with its queue of the card, which outlives this.
  template <class Lane>
    requires spreading
  core_card(crew_type& all, std::size_t core, Lane& lane) noexcept : core_card(all, core) {
    own_.lane = &lane;
  }
  core_card(const core_card&) = delete;
  core_card& operator=(const core_card&) = delete;

  [[nodiscard]] crew_type& all() const noexcept { return *all_; }
  [[nodiscard]] std::size_t core() const noexcept { return core_; }
  // Whether this core has the card, and so what the network is asked.
  [[nodiscard]] bool first() const noexcept { return core_ == 0; }
  [[nodiscard]] Card& itself() noexcept { return *card_; } // on core 0 alone

  // --- io::packet_device and net::machine_card. A frame to send is copied on the other cores, and
  // refused with no_buffer_space when there is no room; they receive none here.
  auto receive(lease into, io::cancel_token stop = {}) {
    return card_->receive(std::move(into), stop);
  }
  io::outcome<void> try_transmit(lease frame) {
    if (first()) {
      if (all_->cores() == 1)
        return card_->try_transmit(std::move(frame));
      // Before each frame of its own go as many of the others as there are other cores, if they
      // have any: a turn of this core can be long, and what is only sent between two turns would
      // be lost for want of room. While some of them wait, this core has no more than its places.
      // has_room() has done it for the frames that it was asked for.
      if (promised_ != 0)
        --promised_;
      else if (lets_out_)
        (void)let_out(all_->cores() - 1);
      count_card();
      io::outcome<void> sent = std::unexpected(io::error::no_buffer_space);
      if (!shares_.full() && (!stands_ || shares_.own() < places_ - others_most_))
        sent = card_->try_transmit(std::move(frame));
      if (sent)
        shares_.took(false);
      else if (sent.error() == io::error::no_buffer_space) {
        refused_ = true;
        had_ = shares_.own();
      }
      return sent;
    }
    if constexpr (spreading)
      if (all_->sends_itself(core_))
        return sends_on_lane(std::move(frame));
    if (!all_->send(core_, frame.bytes(), told_.network))
      return std::unexpected(io::error::no_buffer_space);
    return {};
  }
  // io::bounded_packet_device. On core 0 the others' frames that go before its own go now, and not
  // between this answer and the send. Another core's room is its lane's or, without one, that of
  // its way to core 0. What sends_on_lane() drops itself needs no place.
  [[nodiscard]] bool has_room(std::size_t frames) noexcept {
    if (first()) {
      if (all_->cores() == 1) {
        if constexpr (io::bounded_packet_device<Card>)
          return card_->has_room(frames);
        else
          return true;
      }
      if (lets_out_)
        (void)let_out(all_->cores() - 1);
      count_card();
      const std::size_t all = card_->tx_places(); // 0: it doesn't run, and the send says so
      const bool room =
          all == 0 || (card_->tx_in_flight() + frames <= all &&
                       (!stands_ || shares_.own() + frames <= places_ - others_most_));
      promised_ = room ? frames : 0;
      return room;
    }
    if constexpr (spreading)
      if (all_->sends_itself(core_))
        return own_.lane->mac() != told_.mac || own_.lane->has_room(frames);
    return all_->has_room(core_, frames);
  }
  // Right before `mine` connects to `to`: the answers will come on this core's queue.
  void brings_answers(stack& mine, io::ipv6_endpoint to) const noexcept
    requires spreading
  {
    if (all_->cores() != 1)
      mine.next_connect_from(to, all_->rule(), static_cast<int>(core_));
  }
  [[nodiscard]] io::mac_address mac() const noexcept { return first() ? card_->mac() : told_.mac; }
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept {
    return all_->capabilities();
  }
  // What all cores have of a card's: a frame that is copied has no segments for a card to make.
  [[nodiscard]] static io::packet_capabilities shared(io::packet_capabilities its) noexcept {
    its.mtu = its.mtu < crew_mtu ? its.mtu : crew_mtu;
    its.tso_max_frame = 0;
    return its;
  }
  [[nodiscard]] bool rx_checksum_ok() const noexcept
    requires requires(const Card& card) { card.rx_checksum_ok(); }
  {
    return card_->rx_checksum_ok();
  }
  // Core 0's machine alone looks at the cable.
  [[nodiscard]] bool link_up() const noexcept { return first() && card_->link_up(); }
  std::optional<bool> link_changed() {
    return first() ? std::optional<bool>(card_->link_changed()) : std::nullopt;
  }
  [[nodiscard]] bool ready() const noexcept { return first() && card_->ready(); }
  bool poll() noexcept {
    // Before this turn's look at the cable: once the others hear that it is in, they know their
    // way.
    if constexpr (spreading)
      if (first() && card_->starts() != own_.starts) {
        own_.starts = card_->starts();
        for (std::size_t core = 1; core < all_->cores(); ++core)
          all_->sends_itself(core, card_->has_lane(core));
      }
    if constexpr (requires { card_->poll(); })
      return first() && card_->poll();
    else
      return false;
  }
  [[nodiscard]] time::instant next_deadline() const noexcept {
    time::instant next = stands_ ? look_again_ : time::instant::max();
    if (refused_)
      next = std::min(next, try_again_);
    if (take_again_ != time::instant{})
      next = std::min(next, take_again_);
    if constexpr (spreading)
      if (own_.again != time::instant{})
        next = std::min(next, own_.again);
    if constexpr (requires { card_->next_deadline(); })
      if (first())
        next = std::min(next, card_->next_deadline());
    return next;
  }

  // --- received frames

  // A frame from the cable, on core 0: whether `mine`, its stack, is to have it. The others have
  // their copies then, or the one whose it is has it.
  bool leads(stack& mine, std::span<const std::byte> frame, bool checksum_ok,
             time::instant now) noexcept {
    if (all_->cores() == 1)
      return true;
    const steer_result where = all_->where(frame);
    if (where.to == steer_to::drop)
      return false;
    if (where.to == steer_to::every_core || is_for_all(frame)) {
      // Whether the address is still the machine's is one core's to judge, by one clock.
      if (claims(frame, mine.interface().address))
        return true;
      for (std::size_t core = 1; core < all_->cores(); ++core)
        (void)all_->pass(core, frame, passed_frame::to_that_core, false, checksum_ok);
      return true;
    }
    if (where.to == steer_to::this_core)
      return true;
    if (const auto part = part_of_datagram(frame))
      return leads_part(frame, *part, false, checksum_ok, now);
    return finds(mine, frame, where.core, 0, false, checksum_ok);
  }
  // A frame that this machine sent to itself, on the core that did: whether this one has it.
  bool leads_own(stack& mine, std::span<const std::byte> frame, time::instant now) noexcept {
    if (all_->cores() == 1)
      return true;
    if (const auto part = part_of_datagram(frame))
      return leads_part(frame, *part, true, true, now);
    return finds(mine, frame, core_, 0, true, true);
  }
  // Goes on from `core`, the next to be asked for the frame, when `asked` cores did not know it.
  // Whether this core, which is asked too, is to have it. Who has it when nobody knows it answers
  // for the machine, as one with a single core does: with a reset, or port unreachable.
  bool finds(stack& mine, std::span<const std::byte> frame, std::size_t core, std::uint8_t asked,
             bool own, bool checksum_ok) noexcept {
    const std::size_t cores = all_->cores();
    if (cores == 1)
      return true;
    for (; asked < cores; ++asked, core = (core + 1) % cores) {
      if (core == core_) {
        if (knows_frame(mine, frame))
          return true;
      } else if (all_->pass(core, frame, asked, own, checksum_ok)) {
        return false;
      }
    }
    all_->count_stray();
    return true;
  }
  // The frames that the others have passed here. Whether there were any. Without a free buffer they
  // stay where they are, and are looked at again a millisecond later.
  bool take(stack& mine, buffer_pool& frames, time::instant now) noexcept {
    if (all_->cores() == 1 || now < take_again_)
      return false;
    take_again_ = {};
    frame_ring& inbox = all_->inbox(core_);
    bool any = false;
    lease copy;
    for (std::size_t i = 0; i < at_a_time && !inbox.empty(); ++i) {
      if (copy.empty()) // else the last frame was not for this core
        copy = frames.try_acquire();
      if (copy.empty()) {
        all_->count_no_buffer();
        take_again_ = now + time::milliseconds(1);
        break;
      }
      any = true;
      (void)inbox.drain(
          [&](passed_frame&& it) noexcept {
            const std::span<const std::byte> frame = it.frame();
            if constexpr (spreading)
              if (it.asked == passed_frame::from_lane) {
                if (leads(mine, frame, it.checksum_ok, now)) {
                  fill(copy, frame);
                  mine.input(std::move(copy), it.checksum_ok);
                }
                return;
              }
            if (it.asked != passed_frame::to_that_core &&
                !finds(mine, frame, core_, it.asked, it.own, it.checksum_ok))
              return;
            fill(copy, frame);
            mine.input(std::move(copy), it.checksum_ok);
          },
          1);
    }
    return any;
  }
  // Core 0 puts the others' frames on the cable, if it is `in` and they are of this network. While
  // they have all their places in the card (card_shares.hpp) or there is no buffer, they wait.
  //
  // try_again() has core 0's stack send in this same turn, when a frame of its own was refused and
  // half of its frames have left since, or a millisecond has passed since the last time. By its own
  // clock the stack waits longer each time that it cannot send all it has, which a busy connection
  // never can.
  bool send_out(buffer_pool& frames, bool in, time::instant now, auto&& try_again) noexcept {
    if (all_->cores() == 1)
      return false;
    lets_out_ = &frames;
    in_ = in;
    promised_ = 0; // what was not sent by the end of its turn has no claim on the next
    if (refused_) {
      count_card();
      if (now >= try_again_ || shares_.own() < (had_ + 1) / 2) {
        refused_ = false;
        try_again_ = now + time::milliseconds(1);
        try_again();
      }
    }
    if (full_ && now < look_again_) // to copy a frame for each look would be dear
      return false;
    const bool any = let_out(at_a_time);
    look_again_ = now + time::milliseconds(1);
    return any;
  }
  // What has come on this core's lane, on another core than 0: a flow's frames to its core, and to
  // core 0 all that is no flow. `forged` says whether a frame is one that only this machine itself
  // could send. Without a free buffer they wait in the lane, a millisecond at a time. try_again()
  // as for send_out(). Whether there were any.
  bool take_lane(stack& mine, buffer_pool& frames, time::instant now, auto&& forged,
                 auto&& try_again) noexcept
    requires spreading
  {
    if (refused_ && (own_.lane->sending() < (had_ + 1) / 2 || now >= try_again_)) {
      refused_ = false;
      try_again_ = now + time::milliseconds(1);
      try_again();
    }
    if (now < own_.again)
      return false;
    own_.again = {};
    bool any = false;
    lease& buffer = own_.space;
    for (std::size_t i = 0; i < at_a_time; ++i) {
      if (buffer.empty()) // else the last frame was not for this core, or there was none
        buffer = frames.try_acquire();
      if (buffer.empty()) {
        all_->count_no_buffer();
        own_.again = now + time::milliseconds(1);
        break;
      }
      auto got = own_.lane->try_receive(buffer);
      if (!got)
        break;
      any = true;
      buffer = std::move(got->buffer);
      if (!got->status || forged(std::as_const(buffer).bytes()))
        continue;
      const std::span<const std::byte> frame = std::as_const(buffer).bytes();
      const steer_result where = all_->where(frame);
      if (where.to != steer_to::owner || is_for_all(frame) || part_of_datagram(frame)) {
        if (where.to != steer_to::drop)
          (void)all_->pass(0, frame, passed_frame::from_lane, false, false);
      } else if (finds(mine, frame, where.core, 0, false, false)) {
        mine.input(std::exchange(buffer, lease{}), false);
      }
    }
    return any;
  }

  // --- the news

  // Whether some came since the last look.
  [[nodiscard]] bool has_news() noexcept {
    const std::uint32_t now = all_->news();
    return std::exchange(seen_, now) != now;
  }
  // The machine is in this network from now on: what it sends is.
  void enters(const network_news& now) noexcept { told_ = now; }
  // What it has told the others last, or has heard.
  [[nodiscard]] const network_news& told() const noexcept { return told_; }
  // What waits for room on the card or for a buffer is looked at again at next_deadline().
  [[nodiscard]] bool may_sleep() noexcept {
    return all_->may_sleep(core_, seen_, take_again_ == time::instant{}, first() && !stands_);
  }
  // Whether frames of the others have not reached the card yet, on core 0; or this core's have not
  // left its lane.
  [[nodiscard]] bool has_to_send() noexcept {
    if constexpr (spreading)
      if (own_.lane != nullptr && own_.lane->sending() != 0)
        return true;
    return first() && all_->cores() != 1 && (waits_ || !all_->nothing_out());
  }
  void awake() noexcept { all_->awake(core_); }

private:
  // Between two adapters, or on one whose address the network has not heard of, the frame is lost,
  // as on a cable that is out.
  io::outcome<void> sends_on_lane(lease frame)
    requires spreading
  {
    if (!own_.lane->running() || own_.lane->mac() != told_.mac) {
      all_->count_lost();
      return {};
    }
    try {
      const io::outcome<void> sent = own_.lane->try_transmit(std::move(frame));
      if (!sent && sent.error() == io::error::no_buffer_space) {
        refused_ = true;
        had_ = own_.lane->sending();
      }
      return sent;
    } catch (const failure&) { // the lane's own, which it counts; core 0 sees the adapter end
      return {};
    }
  }

  // A part of a datagram that is too long for a frame: whether this core is to have it. All parts
  // go to the core with the socket, which the first one names by its port; one that comes before
  // the first waits for it. Where a socket is that some code bound on a core's stack itself, none
  // knows: a port of a core's own share is that core's, and another one the first core's, which
  // asks for the machine's addresses. The core that gets the whole answers for the machine. Where
  // each core has a socket the parts are lost, and counted: joined on one core they would let a
  // stranger choose it, and the way that is kept says so of the later ones.
  bool leads_part(std::span<const std::byte> frame, const datagram_part& part, bool own,
                  bool checksum_ok, time::instant now) noexcept {
    std::size_t to = core_;
    if (part.port) {
      if (const auto owner = all_->udp_owner(*part.port))
        to = *owner;
      else if (*part.port >= steering_ephemeral_min)
        to = *part.port % all_->cores();
      static_assert(crew::each_has_it == datagram_ways::no_one_core);
      ways_.goes_to(part.of, to, now);
      if (!own)
        all_->each_early([&](const passed_frame& early, time::instant came) noexcept {
          const auto its = part_of_datagram(early.frame());
          if (!its || its->of != part.of)
            return false;
          if (to == crew::each_has_it)
            all_->count_lost();
          else if (now - came < datagram_joined_within)
            (void)all_->pass(to, early.frame(), passed_frame::to_that_core, false,
                             early.checksum_ok);
          return true;
        });
    } else if (const auto known = ways_.core_of(part.of, now)) {
      to = *known;
    } else if (!own) { // its own come in order
      all_->comes_early(frame, checksum_ok, now);
      return false;
    }
    if (to == core_)
      return true;
    if (to == crew::each_has_it)
      all_->count_lost();
    else
      (void)all_->pass(to, frame, passed_frame::to_that_core, own, checksum_ok);
    return false;
  }

  // What has left the card since the last look, and how the places are divided.
  void count_card() noexcept {
    shares_.has(card_->tx_in_flight());
    places_ = std::min<std::size_t>(card_->tx_places(), card_shares::most);
    others_most_ = card_shares::of_others(places_, all_->cores());
    places_ = std::max(places_, others_most_ + 1);
  }
  // Core 0 puts up to `most` frames of the others on the cable; whether any went. `stands_` says
  // afterwards whether some wait: for places of the others or a buffer, where they lie, or for the
  // card, the first in `waits_`. That is `full_`: the others have places, but core 0 is in them.
  bool let_out(std::size_t most) noexcept {
    bool any = false;
    stands_ = full_ = false;
    for (; most != 0 && (waits_ || !all_->nothing_out()); --most) {
      count_card();
      if (in_ && (shares_.others() >= others_most_ || shares_.full())) {
        stands_ = true;
        break;
      }
      lease copy = lets_out_->try_acquire(); // before the frame leaves its place
      if (copy.empty()) {
        all_->count_no_buffer();
        stands_ = true;
      } else if (waits_) {
        stands_ = full_ = !goes(*waits_, std::move(copy));
        if (!stands_)
          waits_.reset();
      } else {
        (void)all_->take_out([&](passed_frame&& it) noexcept {
          if (goes(it, std::move(copy)))
            return;
          waits_.emplace().put(it.frame());
          waits_->network = it.network;
          stands_ = full_ = true;
        });
      }
      if (stands_)
        break;
      any = true;
    }
    return any;
  }
  // Another core's frame, onto the cable in `copy`. False when the card has no room for it now.
  bool goes(const passed_frame& it, lease copy) noexcept {
    if (!in_ || it.network != told_.network)
      return true; // lost, as on a cable
    fill(copy, it.frame());
    try {
      const auto sent = card_->try_transmit(std::move(copy));
      if (sent)
        shares_.took(true);
      return sent.has_value() || sent.error() != io::error::no_buffer_space;
    } catch (const failure&) { // the card's own: it is counted there, and machine::watch sees it
      return true;
    }
  }

  // Gives the card where it stays: it may be unable to move.
  template <class Board>
  struct made_by {
    Board* board;
    buffer_pool* frames;
    operator Card() const { return board->make_card(*frames); }
  };
  static void fill(lease& copy, std::span<const std::byte> frame) noexcept {
    copy.clear();
    std::memcpy(copy.append(frame.size()).data(), frame.data(), frame.size());
  }

  crew_type* all_;
  [[no_unique_address]] lane_part<Card> own_;
  std::size_t core_ = 0;
  std::optional<Card> card_; // core 0's
  network_news told_{};
  std::uint32_t seen_ = 0;              // of crew::news
  buffer_pool* lets_out_ = nullptr;     // core 0's, for the others' frames, once it has sent any
  bool in_ = false;                     // the cable, when core 0 last looked
  std::optional<passed_frame> waits_{}; // core 0's: the card had no room for it
  card_shares shares_;                  // core 0's: whose the frames in the card are
  std::size_t places_ = 2, others_most_ = 1; // in the card, and of these the others'; count_card()
  // Core 0's: some of the others' frames wait until look_again_, and (full_, only with stands_) the
  // card refused one; a frame of its own was refused since try_again().
  bool stands_ = false, full_ = false, refused_ = false;
  std::size_t had_ = 0;      // of its own frames, that were in the card at the refusal
  std::size_t promised_ = 0; // core 0's: so many of its next frames has_room() has said yes to
  time::instant look_again_{}, try_again_{};
  time::instant take_again_{}; // the inbox, which waits for a buffer until then; else the start
  datagram_ways ways_;         // of those from the cable on core 0, and of this core's own
};

// A machine's address on each core (the top of this file). `Real` is leased_address or
// any_address6.
template <class Real, class Config>
class core_address {
public:
  using state = std::remove_cvref_t<decltype(std::declval<const Real&>().now())>;

  // As Real's. Core 0's stack has the first share of the ports.
  core_address(stack& on, exec::executor& loop, const Config& config) : stack_(&on) {
    if (on.flow_share() == 0)
      real_.emplace(on, loop, config);
  }
  // An IPv6 address of the machine's is one here once this core's stack has checked it, too.
  [[nodiscard]] state now() const noexcept {
    if (real_)
      return real_->now();
    state known = told_;
    if constexpr (std::same_as<typename state::address_type, io::ipv6_address>)
      if (!known.address.is_any()) {
        const auto* const here = stack_->find_ipv6_address(known.address);
        if (here == nullptr || !here->usable()) {
          known.address = {};
          known.from_server = false;
          known.trouble = address_trouble::pending;
        }
      }
    return known;
  }
  // On the other cores.
  void told(const state& now) noexcept { told_ = now; }
  [[nodiscard]] const state& last_told() const noexcept { return told_; }

  // On core 0 alone, as Real's.
  task<void> run(io::cancel_token stop) { return real_->run(stop); }
  void cable_in() noexcept { real_->cable_in(); }
  void cable_back() noexcept { real_->cable_back(); }
  void new_mac(io::mac_address mac) noexcept { real_->new_mac(mac); }
  [[nodiscard]] std::uint32_t leases() const noexcept
    requires requires(const Real& real) { real.leases(); }
  {
    return real_->leases();
  }

private:
  stack* stack_;
  std::optional<Real> real_;
  state told_{};
};

} // namespace vtr::net::detail
