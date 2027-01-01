// What the cores of one net::run_on_every_core of a machine without an operating system share
// (vtr/net_config/every_core.hpp, decision 0289). Core 0 has the network card. Each core has a
// TCP/IP stack of its own, all at the one address, and between them go:
//
//   a received frame     to the core that may know it: into that core's inbox, a copy
//   a frame to send      from the other cores to core 0: into the outbox, a copy
//   what the network is  from core 0 to the others: `network_news`, behind a guard
//   the end              a stop for all, the first failure, who has left
//
// Nobody waits for another core. A full ring loses the frame, as a cable does, and counts it; TCP
// sends it again.
//
// A core that sleeps is woken by `ring`, the board's. The order that no wake is lost by: who writes
// something for a core publishes it (a cell of a ring, or `news_`, with release or stronger), and
// then looks at that core's sync::wake_flag; who goes to sleep sets the flag first and then looks
// at all of it again. Both have a full fence between the two (vtr/sync/rings.hpp).
//
// All of it lives until every core has ended its part.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <optional>
#include <span>
#include <utility>
#include <vtr/allocators/pages.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/failure_note.hpp>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/ip/ipv4.hpp>
#include <vtr/net/steering.hpp>
#include <vtr/net/together.hpp>
#include <vtr/net_config/address_state.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/sync/guarded.hpp>
#include <vtr/sync/rings.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::detail {

// So many objects in pages of their own. Whoever destroys it knows that no core uses one any more.
template <class T>
class paged_array {
public:
  // Throws: out_of_space (no_buffer_space).
  explicit paged_array(std::size_t count)
      : first_(static_cast<T*>(alloc::pages::allocate(count * sizeof(T), alignof(T)))),
        count_(count) {
    if (first_ == nullptr)
      raise<out_of_space>(errc::no_buffer_space);
    std::size_t made = 0;
    try {
      for (; made < count; ++made)
        ::new (static_cast<void*>(first_ + made))
            T; // its bytes stay unwritten where T says nothing
    } catch (...) {
      give_back(made);
      throw;
    }
  }
  paged_array(const paged_array&) = delete;
  paged_array& operator=(const paged_array&) = delete;
  ~paged_array() {
    if (first_ != nullptr)
      give_back(count_);
  }
  [[nodiscard]] T& operator[](std::size_t at) const noexcept { return first_[at]; }
  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] T* begin() const noexcept { return first_; }
  [[nodiscard]] T* end() const noexcept { return first_ + count_; }

private:
  void give_back(std::size_t made) noexcept {
    while (made != 0)
      first_[--made].~T();
    alloc::pages::deallocate(first_, count_ * sizeof(T), alignof(T));
  }
  T* first_;
  std::size_t count_;
};

// A crew has no more cores than that: `refused` below has a bit for each.
inline constexpr std::size_t crew_most = 64;
// The largest payload of a frame on the cable, whatever the card could do.
inline constexpr std::uint16_t crew_mtu = 1500;

// A frame on its way to another core. Default-initialized: `bytes` is written up to `size`.
struct passed_frame {
  static constexpr std::size_t most = 14 + 4 + crew_mtu; // Ethernet's header, a VLAN tag
  static constexpr std::uint8_t to_that_core = 0xff;     // in `asked`: it goes no further
  static constexpr std::uint8_t from_lane =
      0xfe; // in `asked`: core 0 is to lead it (crew_lanes.hpp)

  std::uint32_t network = 0; // to send: in which network it was written (network_news::network)
  std::uint16_t size = 0;
  std::uint8_t asked = 0; // received: how many cores had it before and did not know it
  bool own = false;       // this machine sent it to itself (self_reach.hpp)
  bool checksum_ok = false;
  std::array<std::byte, most> bytes;

  [[nodiscard]] std::span<const std::byte> frame() const noexcept {
    return std::span(bytes).first(size);
  }
  void put(std::span<const std::byte> all) noexcept {
    size = static_cast<std::uint16_t>(all.size());
    std::memcpy(bytes.data(), all.data(), all.size());
  }
};
inline constexpr std::size_t crew_ring = 256; // frames, to each core, and to the cable from all
using frame_ring = sync::mpsc_ring<passed_frame, crew_ring>;
// Frames on their way out of one core that has a socket at a UDP port of all (crew::widen): the
// cores answer faster than one core sends, and who sends over UDP is not told of a loss. What it
// has to hold was counted, with 2,000 clients who call four cores at once.
inline constexpr std::size_t crew_wide = 1024;
using wide_ring = sync::mpsc_ring<passed_frame, crew_wide>;

// What core 0 knows of the network, for the others.
struct network_news {
  std::uint32_t network = 0; // another number: another network, or a card with another address
  bool cable = false;
  time::instant cable_moved{}, asking_since{};
  io::mac_address mac{};
  ip::interface_config interface{};
  std::uint16_t mtu = crew_mtu;
  std::size_t route_count = 0;
  std::array<ip::route, dhcp::max_static_routes> routes{};
  address_state four{};
  address_state6 six{};
  time::instant six_preferred_until{}, six_valid_until{}; // of an address from a server
};

// How many frames went between the cores, as of now.
struct crew_counts {
  std::uint64_t passed = 0; // that another core got to look at
  std::uint64_t strays = 0; // that no core knew, and that each had a copy of: anybody can send them
  // For want of room in a ring, or among the parts that came early; and fragments to a port of all
  // cores.
  std::uint64_t lost = 0;
  std::uint64_t unsent = 0;    // of the lost: those for the cable that the ring to core 0 had no
                               // room for. What sent them may send again
  std::uint64_t no_buffer = 0; // how often frames had to wait in a ring, for the core that takes
                               // them out had no free buffer: none is lost while the ring has room
  std::uint64_t too_large = 0; // over crew_mtu
};

class crew {
public:
  // `core` sleeps, or is about to, and has something to look at. Any core calls it.
  using ring_core = void (*)(void* board, std::size_t core) noexcept;

  // One port that cores listen at. A stream that was accepted there counts itself out.
  class port {
    friend class crew;

  public:
    [[nodiscard]] std::uint16_t number() const noexcept { return number_; }
    // As detail::doors' port (vtr/net/detail/doors.hpp).
    void most(std::uint64_t connections) noexcept {
      most_.store(connections, std::memory_order_relaxed);
    }
    // One more is there: whether that is one too many, which is in no count.
    [[nodiscard]] bool came() noexcept {
      if (open_.fetch_add(1, std::memory_order_relaxed) < most_.load(std::memory_order_relaxed))
        return false;
      ended();
      return true;
    }
    void ended() noexcept { open_.fetch_sub(1, std::memory_order_release); }
    void accept_failed() noexcept {
      open_then_.store(open_.load(std::memory_order_relaxed), std::memory_order_relaxed);
    }
    [[nodiscard]] std::uint64_t open_then() const noexcept {
      return open_then_.load(std::memory_order_relaxed);
    }

  private:
    std::atomic<std::uint64_t> open_{0}, open_then_{0}, most_{UINT64_MAX};
    // Under the guard of the ports.
    io::ipv6_endpoint asked_{};
    std::size_t nth_ = 0; // with port 0: which of a core's; else 0
    std::uint16_t number_ = 0;
    std::size_t listeners_ = 0;     // cores
    held_together* held_ = nullptr; // as doors' port
  };

  // For `cores` at most, each with `listeners` at most. Throws: out_of_space (no_buffer_space).
  crew(std::size_t cores, std::size_t listeners, const random::key& key, void* board,
       ring_core ring)
      : members_(cores), ports_(cores * listeners + spare_ports),
        steering_{.key = key, .cores = static_cast<std::uint16_t>(cores)}, board_(board),
        ring_(ring) {
    if (cores == 1) // nothing goes between cores
      return;
    outbox_.emplace(1);
    early_.emplace(1);
    udp_.emplace(65536);
    for (member& each : members_)
      each.inbox.emplace(1);
  }
  crew(const crew&) = delete;
  crew& operator=(const crew&) = delete;

  // --- core 0, before any other core begins

  // So many are there after all, with this much of the card.
  void settle(std::size_t cores, io::packet_capabilities card) noexcept {
    steering_.cores = static_cast<std::uint16_t>(cores);
    card_ = card;
  }

  // --- any core

  [[nodiscard]] std::size_t cores() const noexcept { return steering_.cores; }
  // Whose a received frame is, by its addresses and ports.
  [[nodiscard]] steer_result where(std::span<const std::byte> frame) const noexcept {
    return steer(steering_, frame);
  }
  [[nodiscard]] const io::packet_capabilities& capabilities() const noexcept { return card_; }

  // Its inbox takes frames from now on, or no more.
  void open(std::size_t core, bool is) noexcept {
    members_[core].open.store(is, std::memory_order_release);
  }
  // A copy of a received frame for that core. False when the core takes none; a frame that there
  // is no room for is lost, which is true.
  bool pass(std::size_t core, std::span<const std::byte> frame, std::uint8_t asked, bool own,
            bool checksum_ok) noexcept {
    member& to = members_[core];
    if (!to.open.load(std::memory_order_acquire))
      return false;
    if (put(inbox(core), frame, [&](passed_frame& it) noexcept {
          it.asked = asked;
          it.own = own;
          it.checksum_ok = checksum_ok;
        })) {
      passed_.fetch_add(1, std::memory_order_relaxed);
      wake(core);
    }
    return true;
  }
  // From now on `core`, whose own call it is, has a larger ring to core 0, for itself alone, until
  // the crew ends. Core 0 needs none. Throws: out_of_space (no_buffer_space).
  void widen(std::size_t core) {
    member& mine = members_[core];
    if (core == 0 || mine.wide)
      return;
    mine.wide.emplace(1);
    mine.way_out.store(&(*mine.wide)[0], std::memory_order_release);
  }
  // Whether so many send()s of that core find room, as of now: its own ring is its alone, in the
  // one of all others another core may be faster.
  [[nodiscard]] bool has_room(std::size_t core, std::size_t frames) const noexcept {
    const wide_ring* const own = members_[core].way_out.load(std::memory_order_relaxed);
    return own != nullptr ? own->has_room(frames) : (*outbox_)[0].has_room(frames);
  }
  // A copy for the cable, from `core`, which is not 0. False when there is no room.
  bool send(std::size_t core, std::span<const std::byte> frame, std::uint32_t network) noexcept {
    const auto rest = [&](passed_frame& it) noexcept { it.network = network; };
    wide_ring* const own = members_[core].way_out.load(std::memory_order_relaxed);
    if (!(own != nullptr ? put(*own, frame, rest) : put((*outbox_)[0], frame, rest))) {
      if (frame.size() <= passed_frame::most)
        unsent_.fetch_add(1, std::memory_order_relaxed);
      return false;
    }
    wake(0);
    return true;
  }
  void count_stray() noexcept { strays_.fetch_add(1, std::memory_order_relaxed); }
  void count_lost() noexcept { lost_.fetch_add(1, std::memory_order_relaxed); }
  void count_no_buffer() noexcept { no_buffer_.fetch_add(1, std::memory_order_relaxed); }
  [[nodiscard]] crew_counts counts() const noexcept {
    return {.passed = passed_.load(std::memory_order_relaxed),
            .strays = strays_.load(std::memory_order_relaxed),
            .lost = lost_.load(std::memory_order_relaxed),
            .unsent = unsent_.load(std::memory_order_relaxed),
            .no_buffer = no_buffer_.load(std::memory_order_relaxed),
            .too_large = too_large_.load(std::memory_order_relaxed)};
  }

  // Core 0 alone writes the news.
  void tell(const network_news& now) noexcept {
    network_.with([&](network_news& kept) { kept = now; });
    something_new();
  }
  [[nodiscard]] network_news told() const noexcept {
    return network_.with([](const network_news& kept) { return kept; });
  }

  // How often something was written that every core looks at: the news, the stop, an end.
  [[nodiscard]] std::uint32_t news() const noexcept {
    return news_.load(std::memory_order_acquire);
  }
  // The core's own calls: it takes from its inbox, and core 0 what is for the cable. Not with one
  // core.
  [[nodiscard]] frame_ring& inbox(std::size_t core) noexcept { return (*members_[core].inbox)[0]; }
  // One frame for the cable to use(passed_frame&&); false when there is none. In turns: one of the
  // ring that all share, and one of each core's own.
  bool take_out(auto&& use) noexcept {
    for (std::size_t i = 0; i < cores(); ++i) {
      const std::size_t from = turn_;
      turn_ = (turn_ + 1) % cores();
      if (from_ring(from, [&](auto& ring) noexcept { return ring.drain(use, 1) != 0; }))
        return true;
    }
    return false;
  }
  [[nodiscard]] bool nothing_out() noexcept {
    for (std::size_t from = 0; from < cores(); ++from)
      if (from_ring(from, [](auto& ring) noexcept { return !ring.empty(); }))
        return false;
    return true;
  }
  // Before it sleeps, having seen `seen` of the news: false when there is something after all.
  // After true, awake(). `takes`: whether it takes from its inbox now, as it does while it has free
  // buffers. `sends`: the same of frames for the cable, on core 0 while the card has room.
  [[nodiscard]] bool may_sleep(std::size_t core, std::uint32_t seen, bool takes,
                               bool sends) noexcept {
    if (cores() == 1)
      return news() == seen;
    members_[core].flag.prepare_sleep();
    if (news() == seen && (!takes || inbox(core).empty()) && (!sends || nothing_out()))
      return true;
    awake(core);
    return false;
  }
  void awake(std::size_t core) noexcept { members_[core].flag.awake(); }

  // --- core 0, for the parts of a datagram that came before its first (core_card.hpp)

  // Keeps a copy. There is room for a few, and the oldest is lost for another one.
  void comes_early(std::span<const std::byte> frame, bool checksum_ok, time::instant now) noexcept {
    if (frame.size() > passed_frame::most) {
      too_large_.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    early_frames& all = (*early_)[0];
    early_frame& place = all.at[all.next++ % all.at.size()];
    if (std::exchange(place.used, true))
      count_lost();
    place.frame.put(frame);
    place.frame.checksum_ok = checksum_ok;
    place.came = now;
  }
  // Those for which done(frame, when it came) is true are kept no longer.
  void each_early(auto&& done) noexcept {
    for (early_frame& each : (*early_)[0].at)
      if (each.used && done(std::as_const(each.frame), each.came))
        each.used = false;
  }

  // --- the end, as vtr/net/detail/doors.hpp has it for net::core_of_all

  void key_pressed() noexcept { by_key_.store(true, std::memory_order_relaxed); }
  [[nodiscard]] bool by_key() const noexcept { return by_key_.load(std::memory_order_relaxed); }
  [[nodiscard]] bool tells_mistake() noexcept {
    return !mistake_told_.exchange(true, std::memory_order_relaxed);
  }
  void in_turn(auto&& use) noexcept {
    turns_.with([&](char&) { use(); });
  }
  // The same for a line of one core's machine, which may be told inside in_turn.
  void tell_line(auto&& use) noexcept {
    lines_.with([&](char&) { use(); });
  }
  void end_all() noexcept {
    if (!ending_.exchange(true, std::memory_order_acq_rel))
      something_new();
  }
  [[nodiscard]] bool ending() const noexcept { return ending_.load(std::memory_order_acquire); }
  // What a core's program threw, or its network. The first counts, and all end. True for that one.
  bool failed(const failure_note& why) noexcept {
    const bool first = first_.with([&](failure_note& kept) {
      if (kept)
        return false;
      kept = why;
      return true;
    });
    end_all();
    return first;
  }
  [[nodiscard]] failure_note failure() const noexcept {
    return first_.with([](const failure_note& kept) { return kept; });
  }
  // The core's network has left, and nothing of it runs any more.
  void left(std::size_t core) noexcept {
    open(core, false);
    members_[core].left.store(true, std::memory_order_release);
    something_new();
  }
  [[nodiscard]] bool has_left(std::size_t core) const noexcept {
    return members_[core].left.load(std::memory_order_acquire);
  }
  // The first of the others that has not, for core 0.
  [[nodiscard]] std::optional<std::size_t> still_there() const noexcept {
    for (std::size_t core = 1; core < cores(); ++core)
      if (!has_left(core))
        return core;
    return {};
  }

  // --- ports, which are the machine's and not a core's

  // The port at `at`, for one more core that listens there: each core calls it once for a port, and
  // its stack says so when it has it already. With port 0, the `nth` of each core are one, which
  // gets a number by `chance` from those that every core gets connections of: not one of 49152 and
  // more (vtr/net/steering.hpp). Throws: state_conflict (address_in_use) when others listen at that
  // number for another address; out_of_space (no_buffer_space) when there are too many ports.
  port& listen(const io::ipv6_endpoint& at, std::size_t nth, std::uint64_t chance) {
    const found mine = guard_.with([&](char&) {
      port *unused = nullptr, *last = nullptr;
      for (port& there : ports_) {
        if (there.listeners_ != 0 && there.asked_ == at && there.nth_ == nth) {
          ++there.listeners_;
          return found{&there};
        }
        if (there.listeners_ != 0 && there.number_ == at.port())
          return found{nullptr, true};
        if (there.listeners_ != 0)
          continue;
        // The place that it had before, whose connections may still be open and count there, or one
        // that nobody has.
        if (at.port() != 0 && there.asked_ == at)
          last = &there;
        else if (unused == nullptr && there.open_.load(std::memory_order_acquire) == 0)
          unused = &there;
      }
      if (last != nullptr)
        unused = last;
      if (unused == nullptr)
        return found{nullptr};
      if (held_together* const theirs = std::exchange(unused->held_, nullptr))
        theirs->its_port = nullptr;
      unused->most(UINT64_MAX);
      unused->asked_ = at;
      unused->nth_ = nth;
      unused->number_ = at.port() != 0 ? at.port() : free_number(chance);
      unused->listeners_ = 1;
      return found{unused};
    });
    if (mine.taken)
      raise<state_conflict>(errc::address_in_use);
    if (mine.it == nullptr)
      raise<out_of_space>(errc::no_buffer_space);
    return *mine.it;
  }
  void leave(port& there) noexcept {
    guard_.with([&](char&) { --there.listeners_; });
  }
  // Whether another core has failed at the same port before this one did: then the person at the
  // console has heard of it.
  [[nodiscard]] bool refused(std::size_t core, const io::ipv6_endpoint& at,
                             std::size_t nth) noexcept {
    const std::uint64_t me = std::uint64_t{1} << core;
    return refusals_.with([&](refusals& all) {
      for (refusal& one : all.last)
        if (one.heard != 0 && one.asked == at && one.nth == nth) {
          const bool again = (one.heard & me) != 0; // it tried anew, and that is news
          one.heard = again ? me : one.heard | me;
          return !again;
        }
      all.last[all.next++ % all.last.size()] = {at, nth, me};
      return false;
    });
  }
  // As doors' of the same names.
  template <class T>
  held_as<T>* hold(port& there) {
    struct made {
      held_as<T>* it;
      bool of_another_type;
    };
    const made mine = guard_.with([&](char&) {
      if (there.held_ == nullptr) {
        auto* const first = new held_as<T>(cores());
        first->its_port = &there;
        there.held_ = first;
        return made{first, false};
      }
      if (there.held_->type != &held_as<T>::tag)
        return made{nullptr, true};
      ++there.held_->users;
      return made{static_cast<held_as<T>*>(there.held_), false};
    });
    if (mine.of_another_type)
      raise<invalid_argument>(errc::invalid_argument);
    return mine.it;
  }
  bool let_go(held_together& it) noexcept {
    return guard_.with([&](char&) {
      if (--it.users != 0)
        return false;
      if (it.its_port != nullptr)
        static_cast<port*>(it.its_port)->held_ = nullptr;
      return true;
    });
  }

  // A UDP port has one socket on the whole machine: false when some core has it. With several
  // cores.
  [[nodiscard]] bool take_udp(std::uint16_t number, std::size_t core) noexcept {
    std::uint8_t nobody = 0;
    return (*udp_)[number].compare_exchange_strong(nobody, static_cast<std::uint8_t>(core + 1),
                                                   std::memory_order_acq_rel);
  }
  void give_udp(std::uint16_t number) noexcept {
    (*udp_)[number].store(0, std::memory_order_release);
  }
  // The same for a port at which each core has a socket of its own: false when a core has the port
  // alone. Each core takes it once, and gives it back once.
  [[nodiscard]] bool take_udp_beside(std::uint16_t number) noexcept {
    std::atomic<std::uint8_t>& its = (*udp_)[number];
    std::uint8_t now = its.load(std::memory_order_relaxed);
    do {
      if (now != 0 && now <= crew_most)
        return false;
    } while (!its.compare_exchange_weak(
        now, static_cast<std::uint8_t>(now == 0 ? crew_most + 1 : now + 1),
        std::memory_order_acq_rel, std::memory_order_relaxed));
    return true;
  }
  void give_udp_beside(std::uint16_t number) noexcept {
    std::atomic<std::uint8_t>& its = (*udp_)[number];
    std::uint8_t now = its.load(std::memory_order_relaxed);
    while (!its.compare_exchange_weak(now,
                                      static_cast<std::uint8_t>(now == crew_most + 1 ? 0 : now - 1),
                                      std::memory_order_acq_rel, std::memory_order_relaxed)) {
    }
  }
  // Which core has it, at the moment; each_has_it for a port of take_udp_beside.
  static constexpr std::size_t each_has_it = crew_most;
  [[nodiscard]] std::optional<std::size_t> udp_owner(std::uint16_t number) const noexcept {
    const std::uint8_t its = (*udp_)[number].load(std::memory_order_relaxed);
    if (its == 0)
      return std::nullopt;
    return std::min<std::size_t>(its - 1u, each_has_it);
  }

protected:
  // Something was written that every core looks at.
  void something_new() noexcept {
    news_.fetch_add(1, std::memory_order_acq_rel);
    for (std::size_t core = 0; core < cores(); ++core)
      wake(core);
  }

private:
  static constexpr std::size_t spare_ports = 16; // whose last connections are still open
  // What others write of a core has cache lines apart from its neighbor's.
  struct alignas(sync::cache_line) member {
    std::optional<paged_array<frame_ring>> inbox{}; // none on a machine with one core
    std::optional<paged_array<wide_ring>> wide{};   // widen()'s; core 0 reads way_out alone
    std::atomic<wide_ring*> way_out{nullptr};       // to it, once it is there
    alignas(sync::cache_line) sync::wake_flag<> flag;
    std::atomic<bool> open{false};
    std::atomic<bool> left{false};
  };
  struct early_frame {
    bool used = false;
    time::instant came{};
    passed_frame frame;
  };
  struct early_frames {
    std::array<early_frame, 8> at; // a ring
    std::size_t next = 0;
  };
  struct found {
    port* it;
    bool taken = false;
  };
  struct refusal {
    io::ipv6_endpoint asked{};
    std::size_t nth = 0;
    std::uint64_t heard = 0; // by which cores; 0 for none
  };
  struct refusals {
    std::array<refusal, 8> last{}; // a ring
    std::size_t next = 0;
  };

  template <class Ring, class Rest>
  bool put(Ring& to, std::span<const std::byte> frame, Rest rest) noexcept {
    if (frame.size() > passed_frame::most) {
      too_large_.fetch_add(1, std::memory_order_relaxed);
      return false;
    }
    if (!to.try_push_with([&](passed_frame& it) noexcept {
          it.put(frame);
          rest(it);
        })) {
      count_lost();
      return false;
    }
    return true;
  }
  // look(ring) for what core `from` alone sends by, or for 0 the ring that all share. False when it
  // has none.
  bool from_ring(std::size_t from, auto look) noexcept {
    if (from == 0)
      return look((*outbox_)[0]);
    wide_ring* const its = members_[from].way_out.load(std::memory_order_acquire);
    return its != nullptr && look(*its);
  }
  void wake(std::size_t core) noexcept {
    if (members_[core].flag.should_ring())
      ring_(board_, core);
  }
  // One from 32768 to 49151 that no port has.
  [[nodiscard]] std::uint16_t free_number(std::uint64_t chance) const noexcept {
    auto number = static_cast<std::uint16_t>(0x8000 | (chance & 0x3fff));
    while (std::any_of(ports_.begin(), ports_.end(), [&](const port& each) {
      return each.listeners_ != 0 && each.number_ == number;
    }))
      number = static_cast<std::uint16_t>(0x8000 | ((number + 1) & 0x3fff));
    return number;
  }

  paged_array<member> members_;
  std::optional<paged_array<frame_ring>> outbox_; // likewise: of the cores that have no wide one
  std::size_t turn_ = 0;                          // core 0's: where take_out looks next
  paged_array<port> ports_;
  flow_steering steering_;
  io::packet_capabilities card_{};
  void* board_;
  ring_core ring_;
  sync::guarded<network_news> network_;
  std::atomic<std::uint32_t> news_{0};
  std::atomic<std::uint64_t> passed_{0}, strays_{0}, lost_{0}, unsent_{0}, no_buffer_{0},
      too_large_{0};
  std::atomic<bool> ending_{false}, by_key_{false}, mistake_told_{false};
  sync::guarded<failure_note> first_;
  sync::guarded<char> turns_, lines_;
  sync::guarded<char> guard_; // of what the ports say is under it
  sync::guarded<refusals> refusals_;
  // With several cores, for each UDP port: 0 for nobody's, 1 more than the number of the core that
  // has it alone, or crew_most and how many cores have a socket there beside each other.
  std::optional<paged_array<std::atomic<std::uint8_t>>> udp_;
  std::optional<paged_array<early_frames>> early_; // likewise; core 0's
};

} // namespace vtr::net::detail
