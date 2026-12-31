// A kept_adapter with a channel for each core (decision 0292), for programs that run on all of
// them, one after another. What the first core does, in this order:
//
//   hv::kept_lanes card(vm);          // as a kept_adapter: before the machine's run()
//   card.shares_out({.cores = 4, ...});
//   ... each other core, once, on itself: card.join(k, ...), or card.stay_out(k). From then on it
//       polls card.lane(k), and sends and receives there
//   card.take_lanes_back();           // no core's program needs the network any more
//   ... until lanes_back(), and until each core has polled its lane idle()
//   card.cores_left();                // and all of them have gone
//
// The adapter is started after shares_out() and stopped after take_lanes_back(). A program on one
// core says `.cores = 1` and gets one channel.
#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <vtr/buffer/lease.hpp>
#include <vtr/hyperv/guest.hpp>
#include <vtr/hyperv/kept_adapter.hpp>
#include <vtr/hyperv/netvsc_further.hpp>
#include <vtr/hyperv/netvsc_lanes.hpp>
#include <vtr/hyperv/netvsc_spread.hpp>
#include <vtr/io/cancel.hpp>

namespace vtr::hyperv {

// The cores of a program, for kept_lanes::shares_out.
struct core_crew {
  std::size_t cores; // that run it, the first one included
  std::size_t most;  // that any program on this machine has: the first call settles it
  spread_key key;    // of the hash that spreads the frames: from entropy
  // Ends that core's sleep, or its next one; from any core. The board outlives the adapter.
  void (*ring)(void* board, std::size_t core) noexcept;
  void* board;
};

namespace detail {

// The further lanes, and by what each core is rung. Not moved: other cores have their addresses.
class further_lanes {
public:
  further_lanes() noexcept = default;
  further_lanes(const further_lanes&) = delete;
  further_lanes& operator=(const further_lanes&) = delete;
  ~further_lanes();
  // Once, for all.most - 1 cores beside the first. Throws: `out_of_space`.
  void make(guest& vm, const core_crew& all);
  [[nodiscard]] std::span<netvsc_further> all() const noexcept { return {lanes_, count_}; }
  // Of that core, 0 for the first.
  [[nodiscard]] core_ring ring_of(std::size_t core) const noexcept;

private:
  struct bell {
    void (*ring)(void* board, std::size_t core) noexcept;
    void* board;
    std::size_t core;
  };
  lease room_; // the bells, then the lanes
  bell* bells_ = nullptr;
  netvsc_further* lanes_ = nullptr;
  std::size_t count_ = 0; // of the lanes; there is one bell more
};

template <>
struct kept_crew<netvsc_lanes> {
  static constexpr bool several = true;
  further_lanes lanes{};
  std::optional<core_crew> now{};         // from shares_out() to cores_left()
  std::optional<io::cancel_source> end{}; // with `now`: requested by take_lanes_back()
  // How often there was no memory to stop the adapter after take_lanes_back(), a second apart.
  static constexpr unsigned most_stops_refused = 5;
  unsigned stops_refused = 0;
  bool at_work = false;          // keep_going() has or starts an adapter for them
  std::size_t receive_pages = 0; // of the present adapter, or the last one
};

} // namespace detail

using kept_lanes = basic_kept_adapter<netvsc_lanes>;
extern template class basic_kept_adapter<netvsc_lanes>;

} // namespace vtr::hyperv
