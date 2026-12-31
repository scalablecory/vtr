// The start and the end of a network adapter, the bodies of netvsc::start and stop, which each
// kind of adapter instantiates in its own source file: netvsc, with one channel, and
// netvsc_lanes, with several. The order of what is asked and told, and which memory goes back
// when, stands here once for both. An adapter with several channels (`Device::several`) has:
//   begin(step), finish(step)     as netvsc's, and for steps of its own after `done`
//   opens(step)                   whether that step opens the further channels
//   open_further(token)           does; false if canceled
//   ready(step)                   the step after it
//   unanswered(step)              the host said nothing to that question
//   first_goodbye, after(goodbye) its order of taking leave
//   end_lanes(), lanes_gone()     tells every lane to end; whether no core uses one any more
//   give_up_lanes()               closes the further channels
//   lanes_closing()               whether the host still has the memory of these
//   withheld()                    whether the host has memory that a lost adapter waits for
// None of them is asked for, or costs anything, where there is one channel.
#pragma once

#include <cstdint>
#include <new>
#include <span>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/hyperv/detail/netvsc_records.hpp>
#include <vtr/hyperv/netvsc.hpp>

namespace vtr::hyperv {

namespace detail {

inline bool page_aligned(const lease& memory) noexcept {
  return reinterpret_cast<std::uintptr_t>(memory.storage()) % shared_page_bytes == 0;
}

// What a host that keeps the rings may still read by them: the device's own messages, and the
// frames that were being sent.
struct left_behind {
  lease work, records;
  std::span<netvsc_send> sends; // in `records`
};
static_assert(sizeof(left_behind) <= netvsc_slots::longest_packet);

// All of it as one lease, which ends with all of it. It lies at `place` in its own records.
inline lease as_one(left_behind all, std::span<std::byte> place) noexcept {
  std::byte* const storage = all.work.storage();
  const std::uint32_t bytes = all.work.capacity();
  auto* const kept = ::new (static_cast<void*>(place.data())) left_behind(std::move(all));
  return {storage, bytes,
          [](void* at, std::byte*) noexcept {
            const left_behind ended = std::move(*static_cast<left_behind*>(at));
            for (netvsc_send& each : ended.sends)
              if (each.busy)
                each.frame.reset();
          },
          kept};
}

} // namespace detail

template <class Device>
task<bool> netvsc::start(channel_offer offer, netvsc_memory memory, netvsc_config config,
                         io::cancel_token token) {
  VTR_ASSERT(config.valid());
  if (stage_ != stage::idle)
    raise<state_conflict>(error::channel_in_use);
  if (!detail::page_aligned(memory.work) || memory.work.capacity() < config.slots.work_bytes() ||
      !detail::page_aligned(memory.records) ||
      memory.records.capacity() < config.slots.record_bytes() ||
      memory.receive_buffer.capacity() > netvsc_receive_buffer_max)
    raise<invalid_argument>(error::bad_shared_memory);
  // While the channel opens the device is still idle, and the bus refuses a second start: that
  // one must not have written anything here.
  const bool opened =
      co_await bus_->open(channel_, offer, std::move(memory.rings),
                          {.vp = config.vp, .out_ring_bytes = config.out_ring_bytes}, token);
  if (!opened)
    co_return false;
  // From here on there is something for stop() to undo.
  config_ = config;
  offer_ = offer.serial;
  stage_ = stage::starting;
  work_ = std::move(memory.work);
  records_ = std::move(memory.records);
  lay_out(config.slots);
  reset();
  interrupts_->attach(channel_, channel_user::polls);

  receive_buffer_ = memory.receive_buffer.storage();
  receive_capacity_ = memory.receive_buffer.capacity();
  receive_gpadl_ = co_await bus_->share(offer, std::move(memory.receive_buffer), token);
  if (!receive_gpadl_)
    co_return false;

  auto& device = static_cast<Device&>(*this);
  for (step next = step::version; next != step::done;) {
    if constexpr (Device::several)
      if (device.opens(next)) {
        const bool all = co_await device.open_further(token);
        if (!all)
          co_return false;
        next = device.ready(next);
        continue;
      }
    device.begin(next);
    const wait_outcome outcome = co_await waits_.until(
        *ex_, [this]() noexcept { return settled() || failed_.has_value(); },
        ex_->now() + config_.reply_timeout, token);
    if (outcome == wait_outcome::canceled)
      co_return false;
    if (failed_)
      failed_->raise();
    if (outcome == wait_outcome::timed_out) {
      if constexpr (Device::several)
        device.unanswered(next);
      raise<io_failure>(error::host_timeout);
    }
    next = device.finish(next);
  }
  stage_ = stage::running;
  watch_host();
  co_return true;
}

template <class Device>
task<netvsc_memory> netvsc::stop(io::cancel_token token) {
  auto& device = static_cast<Device&>(*this);
  // One that was lost has its memory back once the host says so after all, or forgets the guest.
  const bool again = stage_ == stage::lost;
  if (stage_ == stage::idle || (again && device.withheld()))
    co_return netvsc_memory{};
  // Their frames first: without memory for one, nothing has begun.
  task<lease> closing = bus_->close(channel_, token);
  task<lease> unsharing;
  if (receive_gpadl_)
    unsharing = bus_->unshare(*receive_gpadl_, token);
  if (!again) {
    stage_ = stage::stopping;
    unwatch_host();
    if (failed_ && failed_->farewell)
      failed_.reset(); // the stage alone refuses calls from here on
    drop_received();
    // Cut short, it says no more: a host that is told to let go of the receive buffer while it
    // waits for a part of it back has been told two things.
    for (goodbye next = Device::first_goodbye; next != goodbye::done; next = Device::after(next)) {
      if constexpr (Device::several)
        if (next == goodbye::halt) {
          // However the adapter ended: a core may still have the memory. This has no limit, and a
          // stop that is canceled here leaves the rest to the next one.
          device.end_lanes();
          const wait_outcome gone = co_await waits_.until(
              *ex_, [&device]() noexcept { return device.lanes_gone(); }, time::instant::max(),
              token);
          if (gone == wait_outcome::canceled)
            co_return netvsc_memory{};
        }
      if (failed_ || channel_.ended() || token.requested()) {
        if constexpr (Device::several)
          continue;
        else
          break;
      }
      if (device.begin(next))
        // A host that does not answer is told the rest all the same, and the close ends it.
        (void)co_await waits_.until(
            *ex_, [this]() noexcept { return quiet() || failed_.has_value(); },
            ex_->now() + config_.drain_timeout, token);
    }
    interrupts_->detach(channel_);
    if constexpr (Device::several) {
      // The first channel's CLOSE is the end of the whole device for the host, so it is last.
      device.give_up_lanes();
      (void)co_await waits_.until(
          *ex_, [&device]() noexcept { return !device.lanes_closing(); },
          ex_->now() + config_.reply_timeout + rescind_linger, token);
    }
  }

  netvsc_memory memory;
  bool returned = again;
  try {
    memory.rings = co_await std::move(closing);
    returned = returned || !memory.rings.empty(); // or it was canceled
  } catch (const io_failure&) {
  }
  if (const auto shared = std::exchange(receive_gpadl_, std::nullopt)) {
    // A host that kept the rings is not waited for again. But a channel that it has withdrawn it
    // can offer anew only after both.
    if (!returned && bus_->offered(offer_)) {
      bus_->release(*shared);
    } else {
      try {
        memory.receive_buffer = co_await std::move(unsharing);
      } catch (const io_failure&) {
      }
      returned = returned && !memory.receive_buffer.empty();
    }
  }
  const bool canceled = !returned && token.requested();
  if (canceled || (!returned && bus_->offered(offer_))) {
    stage_ = stage::lost;
    if (canceled)
      co_return memory;
    raise<io_failure>(error::host_timeout);
  }
  // With its rings back the host is done with the channel, and so with every packet in it. Of
  // one that is gone it may say nothing: then what it had goes when the rings do.
  const bool done = again || !memory.rings.empty();
  for (netvsc_send& each : slots_.sends)
    if (each.busy) {
      if (done)
        each.frame.reset();
      ++stats_.send_failed;
    }
  if (done) {
    memory.work = std::move(work_);
    memory.records = std::move(records_);
  } else {
    bus_->hold(channel_, detail::as_one({std::move(work_), std::move(records_), slots_.sends},
                                        slots_.packet));
  }
  slots_ = {};
  reset();
  stage_ = stage::idle;
  co_return memory;
}

} // namespace vtr::hyperv
