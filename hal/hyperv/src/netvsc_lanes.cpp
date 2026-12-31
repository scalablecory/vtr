// The first core's side of an adapter with several channels: how it asks for them, gives each to
// its core, gets it back, and closes them. The order of a start and of an end is in
// detail/netvsc_life.hpp, the other cores' side in netvsc_further.cpp.
#include <algorithm>
#include <bit>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/hyperv/detail/netvsc_life.hpp>
#include <vtr/hyperv/netvsc_lanes.hpp>

namespace vtr::hyperv {

netvsc_lanes::~netvsc_lanes() {
  for (netvsc_further& lane : further_) {
    lane_state seen = lane_state::open;
    lane.state_.compare_exchange_strong(seen, lane_state::detached, std::memory_order_acq_rel);
    VTR_ASSERT(seen != lane_state::attached && seen != lane_state::ending);
  }
  give_up_lanes();
  for (netvsc_further& lane : further_) {
    if (lane.state() != lane_state::detached)
      continue;
    if (lane.sending_ != 0 && !held(lane)) { // the last stop() came to its end just now
      lane.change(lane_state::returned, lane.core_.ring);
      continue;
    }
    // As in ~netvsc: the host may still read them, and nobody will hear when it is done.
    for (netvsc_send& each : lane.slots_.sends)
      if (each.busy)
        (void)each.frame.detach();
    lane.sending_ = 0;
    clear(lane);
    lane.change(lane_state::none, lane.core_.ring);
  }
}

// --- starting ---------------------------------------------------------------------------

// Whether a start on that offer uses the first channel alone.
bool netvsc_lanes::alone(std::uint32_t serial) const noexcept {
  return further_.empty() || silent_on_ == serial || lanes_held();
}

// Whether a lane's core has said if it takes part, and has nothing left of the last time.
bool netvsc_lanes::settled_in(const netvsc_further& lane) noexcept {
  return lane.presence_.load(std::memory_order_acquire) != netvsc_further::presence::unknown &&
         lane.state() == lane_state::none;
}

task<bool> netvsc_lanes::start(channel_offer offer, netvsc_memory memory, netvsc_config config,
                               netvsc_spread_config spread, io::cancel_token token) {
  VTR_ASSERT(spread.valid());
  if (stage_ != stage::idle || starting_)
    raise<state_conflict>(error::channel_in_use);
  if (memory.work.capacity() < work_bytes(config.slots))
    raise<invalid_argument>(error::bad_shared_memory);
  struct flag {
    bool* of;
    ~flag() { *of = false; }
  };
  starting_ = true;
  const flag ends(&starting_);
  const wait_outcome settled = co_await waits_.until(
      *ex_,
      [this, serial = offer.serial]() noexcept {
        return !bus_->offered(serial) || alone(serial) || std::ranges::all_of(further_, settled_in);
      },
      time::instant::max(), token);
  if (settled == wait_outcome::canceled)
    co_return false;
  alone_ = alone(offer.serial);
  spread_ = spread;
  if (spread.cores == 0)
    spread_->cores = static_cast<std::uint16_t>(further_.size() + 1);
  VTR_ASSERT(spread_->cores <= further_.size() + 1);
  instance_ = offer.instance;
  receive_id_ = 0;
  served_ = 0;
  spreads_ = false;
  go_.store(false, std::memory_order_relaxed);
  const bool started =
      co_await netvsc::start<netvsc_lanes>(offer, std::move(memory), config, token);
  co_return started;
}

void netvsc_lanes::begin(step what) noexcept {
  if (what == asks_what)
    return ask_rndis(write_spread_question(own_area(request_), ++request_id_),
                     rndis_type::query_complete);
  if (what == asks_for) {
    since_ = bus_->next_serial();
    return ask_nvsp({{nvsp_subchannels, allocate_channels, asked_}});
  }
  if (what == sets_table || what == sets_less)
    return set_table(what == sets_table);
  if (what == step::version)
    receive_id_ = *receive_gpadl_;
  if (what == step::filter) {
    go_.store(true, std::memory_order_release);
    for (const netvsc_further& lane : further_)
      if (lane.opened_)
        lane.core_.ring();
  }
  netvsc::begin(what);
}

netvsc::step netvsc_lanes::finish(step what) {
  const bool good = !request_.refused && reply_.status == rndis_success;
  if (what == asks_what) {
    const auto can = good ? parse_spread_capabilities(reply_.value) : std::nullopt;
    if (good && !can)
      ++stats_.unexpected;
    if (!can || can->channels < 2 || can->entries < 2)
      return step::filter;
    const auto there = std::ranges::count_if(further_, [](const netvsc_further& lane) {
      return lane.presence_.load(std::memory_order_acquire) == netvsc_further::presence::there;
    });
    asked_ = std::min(static_cast<std::uint32_t>(there), can->channels - 1);
    entries_ =
        std::bit_floor(std::min(can->entries, static_cast<std::uint32_t>(spread_entries_max)));
    return asked_ == 0 ? step::filter : asks_for;
  }
  if (what == asks_for) {
    const auto& words = nvsp_reply_.words;
    if (words[0] != nvsp_subchannels)
      ++stats_.unexpected;
    given_ =
        words[0] == nvsp_subchannels && words[1] == nvsp_success ? std::min(words[2], asked_) : 0;
    return given_ == 0 ? step::filter : opens_them;
  }
  if (what == sets_table && !good)
    return sets_less;
  if (what == sets_table || what == sets_less) {
    spreads_ = good;
    return step::filter;
  }
  const step next = netvsc::finish(what);
  return what == step::offloads && !alone_ && version_ >= nvsp_with_subchannels ? asks_what : next;
}

void netvsc_lanes::unanswered(step what) noexcept {
  if (what == asks_what || what == asks_for || what == sets_table || what == sets_less)
    silent_on_ = offer_;
}

std::size_t netvsc_lanes::offers_there() const noexcept {
  std::size_t count = 0;
  for (std::uint32_t number = 1; number <= given_; ++number)
    if (bus_->find_further(instance_, static_cast<std::uint16_t>(number), since_))
      ++count;
  return count;
}

// Opens a channel for each core that takes part, as far as the host's offers reach, then gives
// all of them away. Until then every lane is this core's, so that one can be left out: without
// memory, refused, or withdrawn.
task<bool> netvsc_lanes::open_further(io::cancel_token token) {
  const wait_outcome offered = co_await waits_.until(
      *ex_, [this]() noexcept { return failed_.has_value() || offers_there() == given_; },
      ex_->now() + spread_->offers_timeout, token);
  if (offered == wait_outcome::canceled)
    co_return false;
  std::uint32_t number = 0;
  for (netvsc_further& lane : further_) {
    if (failed_)
      failed_->raise();
    if (lane.presence_.load(std::memory_order_acquire) != netvsc_further::presence::there)
      continue;
    std::optional<channel_offer> offer;
    while (!offer && number < given_)
      offer = bus_->find_further(instance_, static_cast<std::uint16_t>(++number), since_);
    if (!offer)
      break;
    const bool went_on = co_await open_lane(lane, *offer, token);
    if (!went_on)
      co_return false;
  }
  if (failed_)
    failed_->raise();
  give_lanes();
  co_return true;
}

// False if canceled. True also if the lane is left out.
task<bool> netvsc_lanes::open_lane(netvsc_further& lane, channel_offer offer,
                                   io::cancel_token token) {
  const auto pages = [this](std::size_t bytes) {
    return spread_->pages(spread_->context,
                          (bytes + shared_page_bytes - 1) / shared_page_bytes * shared_page_bytes);
  };
  clear(lane);
  lease rings = pages(spread_->ring_bytes);
  lease work = pages(spread_->slots.work_bytes());
  lease records = pages(spread_->slots.record_bytes());
  if (rings.empty() || work.empty() || records.empty())
    co_return true;
  // Unless it opens, the bus has the rings for as long as the host may.
  lane.given_up_ = true;
  bool silent = false;
  try {
    const bool opened = co_await bus_->open(
        lane.channel_, offer, std::move(rings),
        {.vp = lane.core_.vp, .out_ring_bytes = spread_->out_ring_bytes}, token);
    if (!opened)
      co_return false;
  } catch (const io_failure& why) {
    silent = why.is(error::host_timeout);
    if (!silent)
      co_return true; // refused
  } catch (const state_conflict&) {
    co_return true; // withdrawn
  } catch (const out_of_space&) {
    co_return true;
  }
  if (silent) {
    silent_on_ = offer_;
    raise<io_failure>(error::host_timeout);
  }
  lane.given_up_ = false;
  lane.opened_ = true;
  lane.owes_ = false;
  lane.number_ = offer.subchannel;
  lane.broken_.store(false, std::memory_order_relaxed);
  lane.gift_ = {.work = std::move(work),
                .records = std::move(records),
                .slots = spread_->slots,
                .mtu = mtu_,
                .mac = mac_,
                .receive_buffer = receive_buffer_,
                .receive_bytes = receive_bytes_,
                .section_bytes = section_bytes_,
                .drain_timeout = config_.drain_timeout,
                .go = &go_};
  co_return true;
}

void netvsc_lanes::give_lanes() noexcept {
  for (netvsc_further& lane : further_) {
    if (!lane.opened_)
      continue;
    if (lane.channel_.ended()) {
      give_up(lane);
      continue;
    }
    ++served_;
    lane.change(lane_state::open, lane.core_.ring);
  }
}

std::uint16_t netvsc_lanes::lane_of(std::uint16_t core) const noexcept {
  VTR_ASSERT(core <= further_.size());
  if (core == 0 || further_[core - 1u].opened_)
    return core;
  // The others are dealt out in turn.
  std::size_t left = core % (served_ + 1);
  for (std::uint16_t each = 1; left != 0 && each <= further_.size(); ++each)
    if (further_[each - 1u].opened_ && --left == 0)
      return each;
  return 0;
}

std::uint16_t netvsc_lanes::channel_of(std::uint16_t core) const noexcept {
  const std::uint16_t its = lane_of(core);
  return its == 0 ? std::uint16_t{0} : further_[its - 1u].number_;
}

// An entry is the core's whose number is the entry's, modulo the cores, as net::receive_spread
// has it: change both. It names the channel on which that core's frames come.
void netvsc_lanes::set_table(bool udp) noexcept {
  std::array<std::uint16_t, spread_entries_max> table{};
  for (std::uint32_t entry = 0; entry < entries_; ++entry)
    table[entry] = channel_of(static_cast<std::uint16_t>(entry % spread_->cores));
  // Longer than any other request, so it has a place of its own, behind those.
  const std::span<std::byte> area(
      work_.storage() + (work_bytes(config_.slots) - spread_request_bytes), spread_request_bytes);
  const std::size_t bytes =
      write_spread(area, ++request_id_, spread_->key, std::span(table).first(entries_), udp);
  request_ = {.transaction = next_transaction()};
  reply_type_ = rndis_type::set_complete;
  if (send_rndis(request_.transaction, area.first(bytes), {}, {}, true) == sent::full)
    fail(error::host_unreachable);
}

// --- stopping ---------------------------------------------------------------------------

task<netvsc_memory> netvsc_lanes::stop(io::cancel_token token) {
  return netvsc::stop<netvsc_lanes>(token);
}

bool netvsc_lanes::begin(goodbye what) noexcept {
  if (what == goodbye::drain)
    end_lanes(); // beside this channel's
  // While the host lacks an answer for a part of the buffer, it is not told to let go of it. What
  // comes on a broken ring counts as unread.
  if (what == goodbye::revoke && std::ranges::any_of(further_, [](netvsc_further& lane) noexcept {
        return lane.opened_ && (lane.owes_ || lane.channel_.ended() || lane.channel_.unread());
      }))
    return false;
  return netvsc::begin(what);
}

// Only this core changes "attached"; a core that takes its lane at this moment is asked for it.
void netvsc_lanes::end_lanes() noexcept {
  for (netvsc_further& lane : further_) {
    lane_state seen = lane_state::open;
    if (!lane.state_.compare_exchange_strong(seen, lane_state::detached,
                                             std::memory_order_acq_rel) &&
        seen == lane_state::attached)
      lane.change(lane_state::ending, lane.core_.ring);
  }
}

bool netvsc_lanes::end_without_stop() noexcept {
  end_lanes();
  if (!lanes_gone())
    return false;
  give_up_lanes();
  return true;
}

bool netvsc_lanes::lanes_gone() const noexcept {
  return std::ranges::none_of(further_, [](const netvsc_further& lane) noexcept {
    const lane_state now = lane.state();
    return now == lane_state::open || now == lane_state::attached || now == lane_state::ending;
  });
}

// Closes a channel that no core uses. The bus gets the memory that the host may use; the records,
// with the frames, stay until look_at() finds it done.
void netvsc_lanes::give_up(netvsc_further& lane) noexcept {
  bus_->hold(lane.channel_, std::move(lane.gift_.work.empty() ? lane.work_ : lane.gift_.work));
  lane.gift_.records.reset();
  bus_->give_up(lane.channel_);
  lane.opened_ = false;
  lane.given_up_ = true;
}

void netvsc_lanes::give_up_lanes() noexcept {
  bool some = false;
  for (netvsc_further& lane : further_)
    if (lane.opened_) {
      give_up(lane);
      some = true;
    }
  if (some)
    (void)bus_->post_further_closes(instance_);
}

bool netvsc_lanes::held(const netvsc_further& lane) const noexcept {
  return lane.given_up_ && bus_->holds(lane.channel_.rings_share());
}
bool netvsc_lanes::lanes_held() const noexcept {
  return std::ranges::any_of(further_, [this](const netvsc_further& lane) { return held(lane); });
}
bool netvsc_lanes::withheld() const noexcept {
  return bus_->holds(channel_.rings_share()) || bus_->holds(receive_id_);
}

bool netvsc_lanes::lanes_returned() const noexcept {
  return std::ranges::all_of(further_, [](const netvsc_further& lane) noexcept {
    const lane_state now = lane.state();
    return now == lane_state::none || now == lane_state::returned;
  });
}

void netvsc_lanes::cores_left() noexcept {
  for (netvsc_further& lane : further_) {
    VTR_ASSERT(lane.idle()); // else a core that has gone still has it
    lane.presence_.store(netvsc_further::presence::unknown, std::memory_order_relaxed);
  }
}

// --- at any time ------------------------------------------------------------------------

bool netvsc_lanes::poll() noexcept {
  const bool moved = look();
  waits_.wake(); // what the other cores change, no message tells
  return netvsc::poll() || moved;
}

bool netvsc_lanes::look() noexcept {
  bool moved = false;
  for (netvsc_further& lane : further_)
    moved = look_at(lane) || moved;
  return moved;
}

bool netvsc_lanes::look_at(netvsc_further& lane) noexcept {
  switch (lane.state()) {
  case lane_state::open:
  case lane_state::attached: {
    if (failed_ || (stage_ != stage::starting && stage_ != stage::running))
      return false;
    // The first channel still works, so the host is told goodbye.
    if (lane.broken_.load(std::memory_order_acquire))
      end({.channel = lane.failed_->channel, .said = lane.failed_->said, .farewell = true});
    else if (lane.channel_.ended()) // seen here, as its core may compute
      end({.channel = error::channel_ended, .farewell = true});
    else
      return false;
    return true;
  }
  case lane_state::detached:
    if (lane.opened_)
      return false; // stop() has still to give it up
    if (lane.sending_ != 0) {
      if (held(lane))
        return false;
      lane.change(lane_state::returned, lane.core_.ring);
      return true;
    }
    clear(lane);
    lane.change(lane_state::none, lane.core_.ring);
    return true;
  case lane_state::none:
    if (!lane.opened_)
      clear(lane);
    return false;
  case lane_state::ending:
  case lane_state::returned:
    return false;
  }
  return false;
}

// The records of a lane that no core uses, once they own nothing.
void netvsc_lanes::clear(netvsc_further& lane) noexcept {
  lane.slots_ = {};
  lane.records_.reset();
}

std::optional<std::uint16_t> netvsc_lanes::waits_for() const noexcept {
  for (std::size_t i = 0; i < further_.size(); ++i) {
    const netvsc_further& lane = further_[i];
    const lane_state now = lane.state();
    if (now == lane_state::ending ||
        (stage_ == stage::stopping
             ? now == lane_state::attached
             : starting_ && stage_ == stage::idle && !settled_in(lane) && !held(lane)))
      return static_cast<std::uint16_t>(i + 1);
  }
  return std::nullopt;
}

} // namespace vtr::hyperv
