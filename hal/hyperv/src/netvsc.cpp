// The adapter's life: the questions start() asks, one at a time, and how stop() takes leave.
// netvsc_data.cpp reads the answers off the channel.
#include <algorithm>
#include <cstring>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/hyperv/netvsc.hpp>
#include <vtr/io/packet.hpp>

namespace vtr::hyperv {

namespace {

// The longest RNDIS transfer the guest says it takes. A host's is one message in one section
// of the receive buffer, and this is more than any section holds.
constexpr std::uint32_t max_transfer_bytes = 0x4000;
// What a frame of the MTU takes besides: the longest header in front, and Ethernet's.
constexpr std::uint32_t transfer_overhead =
    static_cast<std::uint32_t>(rndis_packet_bytes + rndis_tag_bytes + io::ethernet_header_bytes);

// The NDIS version a guest claims with each NVSP version: major, minor.
constexpr std::array<std::uint32_t, 2> ndis_version_for(nvsp_version version) noexcept {
  return version >= nvsp_version::v5 ? std::array{6u, 30u} : std::array{6u, 1u};
}
constexpr std::uint32_t vlan_capability = 8; // of NVSP's configuration: tags beside the frame

bool page_aligned(const lease& memory) noexcept {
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
lease as_one(left_behind all, std::span<std::byte> place) noexcept {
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

} // namespace

netvsc::netvsc(exec::executor& executor, vmbus& bus, vmbus_interrupts& interrupts) noexcept
    : ex_(&executor), bus_(&bus), interrupts_(&interrupts), channel_(executor) {
  tick_.owner = this;
  tick_.on_fire = [](exec::timer* timer) noexcept {
    netvsc* const device = static_cast<tick_timer*>(timer)->owner;
    device->ticked_ = true; // for the next poll, which reads what has come first
    device->arm_tick();
  };
}

netvsc::~netvsc() {
  VTR_ASSERT(waiter_ == nullptr && waits_.empty());
  unwatch_host();
  if (stage_ == stage::idle)
    return;
  if (receive_gpadl_)
    bus_->release(*receive_gpadl_);
  // Somebody else's memory, whose owner may go before the bus: nobody gets it back.
  for (netvsc_send& each : slots_.sends)
    if (each.busy)
      (void)each.frame.detach();
  bus_->hold(channel_, std::move(work_));
}

// Makes the records in records_, which holds them (start() checked). They end with its use:
// none owns anything once stop() has emptied the frames.
void netvsc::lay_out(netvsc_slots slots) noexcept {
  std::byte* at = records_.storage();
  const auto make = [&at]<class Record>(std::span<Record>& out, std::size_t count) noexcept {
    static_assert(alignof(Record) <= alignof(netvsc_send));
    auto* const first = reinterpret_cast<Record*>(at);
    for (std::size_t i = 0; i < count; ++i)
      ::new (static_cast<void*>(first + i)) Record{};
    out = {first, count};
    at += count * sizeof(Record);
  };
  make(slots_.sends, slots.sends);
  make(slots_.transfers, slots.transfers);
  make(slots_.packet, netvsc_slots::longest_packet); // read as 8-byte words
  make(slots_.received, slots.received);
}

// Everything but the memory and the counters, as in a new device.
void netvsc::reset() noexcept {
  failed_.reset();
  initialized_ = link_up_ = again_ = keepalive_due_ = false;
  version_index_ = 0;
  receive_gpadl_.reset();
  receive_buffer_ = nullptr;
  receive_capacity_ = receive_bytes_ = section_bytes_ = 0;
  nvsp_transaction_ = 0;
  reply_type_.reset();
  request_ = keepalive_ = {};
  sending_ = received_first_ = received_count_ = 0;
  for (std::uint32_t i = 0; i < slots_.sends.size(); ++i) {
    slots_.sends[i].busy = false;
    slots_.sends[i].next = i + 1;
  }
  free_send_ = 0;
  for (std::uint32_t i = 0; i < slots_.transfers.size(); ++i)
    slots_.transfers[i] = {.next = i + 1};
  free_transfer_ = 0;
  owed_transfer_ = static_cast<std::uint32_t>(slots_.transfers.size());
  transfers_used_ = 0;
}

// --- starting ---------------------------------------------------------------------------

task<bool> netvsc::start(channel_offer offer, netvsc_memory memory, netvsc_config config,
                         io::cancel_token token) {
  VTR_ASSERT(config.valid());
  if (stage_ != stage::idle)
    raise<state_conflict>(error::channel_in_use);
  if (!page_aligned(memory.work) || memory.work.capacity() < config.slots.work_bytes() ||
      !page_aligned(memory.records) || memory.records.capacity() < config.slots.record_bytes() ||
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
  interrupts_->attach(channel_);

  receive_buffer_ = memory.receive_buffer.storage();
  receive_capacity_ = memory.receive_buffer.capacity();
  receive_gpadl_ = co_await bus_->share(offer, std::move(memory.receive_buffer), token);
  if (!receive_gpadl_)
    co_return false;

  for (step next = step::version; next != step::done;) {
    begin(next);
    const wait_outcome outcome = co_await waits_.until(
        *ex_, [this]() noexcept { return settled() || failed_.has_value(); },
        ex_->now() + config_.reply_timeout, token);
    if (outcome == wait_outcome::canceled)
      co_return false;
    if (failed_)
      failed_->raise();
    if (outcome == wait_outcome::timed_out)
      raise<io_failure>(error::host_timeout);
    next = finish(next);
  }
  stage_ = stage::running;
  watch_host();
  co_return true;
}

void netvsc::begin(step what) noexcept {
  const std::span<std::byte> area = own_area(request_);
  const auto ask = [&](rndis_object object) {
    ask_rndis(write_rndis_query(area, ++request_id_, object), rndis_type::query_complete);
  };
  const auto set = [&](rndis_object object, std::span<const std::byte> value) {
    ask_rndis(write_rndis_set(area, ++request_id_, object, value), rndis_type::set_complete);
  };
  switch (what) {
  case step::version: {
    const auto proposed = static_cast<std::uint32_t>(nvsp_versions[version_index_]);
    return ask_nvsp({{static_cast<std::uint32_t>(nvsp_type::init), proposed, proposed}});
  }
  case step::receive_buffer: {
    if (version_ >= nvsp_version::v2)
      tell_nvsp({{static_cast<std::uint32_t>(nvsp_type::ndis_config),
                  config_.mtu + static_cast<std::uint32_t>(io::ethernet_header_bytes), 0,
                  vlan_capability}});
    const auto ndis = ndis_version_for(version_);
    tell_nvsp({{static_cast<std::uint32_t>(nvsp_type::ndis_version), ndis[0], ndis[1]}});
    return ask_nvsp({{static_cast<std::uint32_t>(nvsp_type::receive_buffer), *receive_gpadl_,
                      receive_buffer_id}});
  }
  case step::initialize:
    return ask_rndis(write_rndis_initialize(area, ++request_id_, max_transfer_bytes),
                     rndis_type::initialize_complete);
  case step::address:
    return ask(rndis_object::permanent_address);
  case step::frame_size:
    return ask(rndis_object::maximum_frame_size);
  case step::link:
    return ask(rndis_object::media_connect_status);
  case step::offloads: {
    const offloads_off value(version_);
    return set(rndis_object::offload_parameters, std::span(value.bytes).first(value.size));
  }
  case step::filter: {
    constexpr std::uint32_t frames = filter_directed | filter_all_multicast | filter_broadcast;
    return set(rndis_object::packet_filter, std::as_bytes(std::span(&frames, 1)));
  }
  case step::done:
    return;
  }
}

// Takes the answer to `what` and says what comes next.
netvsc::step netvsc::finish(step what) {
  if (what == step::version)
    return finish_version();
  if (what == step::receive_buffer) {
    finish_receive_buffer();
    return step::initialize;
  }
  // Offloads that stay on cost nothing but checksums the host might leave to the guest.
  if (request_.refused || (reply_.status != rndis_success && what != step::offloads))
    raise<io_failure>(netvsc_error::refused);
  switch (what) {
  case step::initialize:
    initialized_ = true;
    if (!reply_.conforms || reply_.max_transfer < 1500 + transfer_overhead)
      raise<protocol_failure>(netvsc_error::bad_reply);
    mtu_ = static_cast<std::uint16_t>(
        std::min<std::uint32_t>(config_.mtu, reply_.max_transfer - transfer_overhead));
    break;
  case step::address:
    if (reply_.value.size() != sizeof mac_.bytes)
      raise<protocol_failure>(netvsc_error::bad_reply);
    std::memcpy(&mac_.bytes, reply_.value.data(), sizeof mac_.bytes);
    if (mac_.is_multicast() || mac_ == io::mac_address{})
      raise<protocol_failure>(netvsc_error::bad_reply);
    break;
  case step::frame_size: {
    const std::uint32_t most = reply_number();
    if (most < 1500)
      raise<protocol_failure>(netvsc_error::bad_reply);
    mtu_ = static_cast<std::uint16_t>(std::min<std::uint32_t>(mtu_, most));
    break;
  }
  case step::link:
    link_up_ = reply_number() == 0;
    break;
  default:
    break;
  }
  return static_cast<step>(std::to_underlying(what) + 1);
}

// A host answers a version it does not know with a failure, or with no status at all.
netvsc::step netvsc::finish_version() {
  if (nvsp_reply_.type() != nvsp_type::init_complete)
    raise<protocol_failure>(netvsc_error::bad_reply);
  if (nvsp_reply_.words[3] == nvsp_success) {
    version_ = nvsp_versions[version_index_];
    return step::receive_buffer;
  }
  if (++version_index_ == nvsp_versions.size())
    raise<io_failure>(netvsc_error::no_version);
  return step::version;
}

// The host divides the receive buffer into equal parts and says how: one section, from the
// start, whose parts hold a frame of the MTU at least.
void netvsc::finish_receive_buffer() {
  const auto& words = nvsp_reply_.words;
  if (nvsp_reply_.type() != nvsp_type::receive_buffer_complete)
    raise<protocol_failure>(netvsc_error::bad_reply);
  if (words[1] != nvsp_success)
    raise<io_failure>(netvsc_error::refused);
  const std::uint32_t sections = words[2], offset = words[3], part = words[4], parts = words[5];
  if (sections != 1 || offset != 0 || parts == 0 ||
      part < config_.mtu + rndis_packet_bytes + io::ethernet_header_bytes ||
      std::uint64_t{part} * parts > receive_capacity_)
    raise<protocol_failure>(netvsc_error::bad_reply);
  section_bytes_ = part;
  receive_bytes_ = part * parts;
}

std::uint32_t netvsc::reply_number() const {
  std::uint32_t value = 0;
  if (reply_.value.size() != sizeof value)
    raise<protocol_failure>(netvsc_error::bad_reply);
  std::memcpy(&value, reply_.value.data(), sizeof value);
  return value;
}

// --- stopping ---------------------------------------------------------------------------

task<netvsc_memory> netvsc::stop(io::cancel_token token) {
  // One that was lost has its memory back once the host says so after all, or forgets the guest.
  const bool again = stage_ == stage::lost;
  if (stage_ == stage::idle || (again && bus_->withheld_pages() != 0))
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
    for (goodbye next = goodbye::drain;
         next != goodbye::done && !failed_ && !channel_.ended() && !token.requested();
         next = static_cast<goodbye>(std::to_underlying(next) + 1)) {
      if (begin(next))
        // A host that does not answer is told the rest all the same, and the close ends it.
        (void)co_await waits_.until(
            *ex_, [this]() noexcept { return quiet() || failed_.has_value(); },
            ex_->now() + config_.drain_timeout, token);
    }
    interrupts_->detach(channel_);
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
    bus_->hold(channel_,
               as_one({std::move(work_), std::move(records_), slots_.sends}, slots_.packet));
  }
  slots_ = {};
  reset();
  stage_ = stage::idle;
  co_return memory;
}

// Says the next thing to a host about to be left. True if it is worth waiting for.
bool netvsc::begin(goodbye what) noexcept {
  const bool can_ask = initialized_ && request_.transaction == 0;
  switch (what) {
  case goodbye::drain:
    return true;
  case goodbye::filter: {
    if (!can_ask)
      return false;
    const std::uint32_t none = 0;
    ask_rndis(write_rndis_set(own_area(request_), ++request_id_, rndis_object::packet_filter,
                              std::as_bytes(std::span(&none, 1))),
              rndis_type::set_complete);
    return true;
  }
  case goodbye::halt:
    if (!can_ask)
      return false;
    ask_rndis(write_rndis_halt(own_area(request_), ++request_id_), std::nullopt);
    return true;
  case goodbye::revoke:
    // The last word: a host stops serving the channel at it, and answers nothing.
    if (receive_bytes_ != 0)
      tell_nvsp(
          {{static_cast<std::uint32_t>(nvsp_type::revoke_receive_buffer), receive_buffer_id}});
    return false;
  case goodbye::done:
    return false;
  }
  return false;
}

} // namespace vtr::hyperv
