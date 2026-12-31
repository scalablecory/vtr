// The questions that start() asks, one at a time, what their answers mean, and what stop() says.
// Their order is in detail/netvsc_life.hpp; netvsc_data.cpp sends them and takes the answers.
#include <algorithm>
#include <cstring>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/hyperv/detail/netvsc_life.hpp>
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

} // namespace

netvsc::netvsc(exec::executor& executor, vmbus& bus, vmbus_interrupts& interrupts) noexcept
    : netvsc_lane(executor), ex_(&executor), bus_(&bus), interrupts_(&interrupts) {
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

// Everything but the memory and the counters, as in a new device.
void netvsc::reset() noexcept {
  reset_lane();
  initialized_ = link_up_ = keepalive_due_ = false;
  version_index_ = 0;
  receive_gpadl_.reset();
  receive_capacity_ = 0;
  nvsp_transaction_ = 0;
  reply_type_.reset();
  request_ = keepalive_ = {};
}

// --- starting ---------------------------------------------------------------------------

template task<bool> netvsc::start<netvsc>(channel_offer offer, netvsc_memory memory,
                                          netvsc_config config, io::cancel_token token);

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

template task<netvsc_memory> netvsc::stop<netvsc>(io::cancel_token token);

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
