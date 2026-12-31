// The adapter's own messages on its first channel, and what else the host says there. The frames
// are the lane's, whose code for this adapter is made here.
#include <algorithm>
#include <cstring>
#include <utility>
#include <vtr/hyperv/detail/netvsc_lane_impl.hpp>
#include <vtr/hyperv/netvsc.hpp>

namespace vtr::hyperv {

template class netvsc_lane<netvsc>;

// --- asking -----------------------------------------------------------------------------

std::uint64_t netvsc::next_transaction() noexcept { return own_transaction | ++own_transactions_; }

void netvsc::ask_nvsp(const nvsp_message& message) noexcept {
  nvsp_transaction_ = next_transaction();
  // Little else is sent while the device starts, so a full ring is a host that reads nothing.
  if (send({.completion_requested = true,
            .transaction = nvsp_transaction_,
            .payload = detail::bytes_of(message)}) == sent::full)
    fail(error::host_unreachable);
}

void netvsc::tell_nvsp(const nvsp_message& message) noexcept {
  if (send({.payload = detail::bytes_of(message)}) == sent::full)
    fail(error::host_unreachable);
}

// The device's own messages lie after the frames' headers.
std::span<std::byte> netvsc::own_area(const own_message& which) const noexcept {
  const std::size_t index = slots_.sends.size() + (&which == &request_ ? 0 : 1);
  return {work_.storage() + rndis_request_bytes * index, rndis_request_bytes};
}

// Sends the first `bytes` of the request's area, to be answered by `reply` if there is one.
void netvsc::ask_rndis(std::size_t bytes, std::optional<rndis_type> reply) noexcept {
  request_ = {.transaction = next_transaction()};
  reply_type_ = reply;
  if (send_rndis(request_.transaction, own_area(request_).first(bytes), {}, {}, true) == sent::full)
    fail(error::host_unreachable);
}

// [MS-RNDIS] wants every keepalive answered. If several come before one can be, the last is.
void netvsc::answer_keepalive() noexcept {
  if (!keepalive_due_ || keepalive_.transaction != 0)
    return;
  const std::span<std::byte> area = own_area(keepalive_);
  const std::size_t bytes = write_rndis_keepalive_complete(area, keepalive_id_);
  const std::uint64_t transaction = next_transaction();
  const sent outcome = send_rndis(transaction, area.first(bytes), {}, {}, true);
  if (outcome == sent::full)
    return ask_for_room();
  keepalive_due_ = false;
  if (outcome == sent::yes)
    keepalive_.transaction = transaction;
}

// --- the keepalive ([MS-RNDIS] 3.1.2, 3.1.6) ---------------------------------------------
// A tick only counts, so that a message costs a store and no timer. A silence is noticed after
// four whole ticks: keepalive_idle, and up to one tick more.

void netvsc::watch_host() noexcept {
  ticked_ = heard_ = false;
  quiet_ = 0;
  arm_tick();
}
void netvsc::unwatch_host() noexcept {
  ex_->disarm(tick_);
  ticked_ = false;
  probe_ = probe::none;
}
void netvsc::arm_tick() noexcept {
  ex_->arm(tick_, ex_->now() + time::nanoseconds(config_.keepalive_idle.ns / 4));
}

void netvsc::on_tick() noexcept {
  ticked_ = false;
  if (std::exchange(heard_, false)) {
    quiet_ = 0;
    if (!reply_type_) // one that was never sent, or never delivered, is not needed now
      probe_ = probe::none;
    return;
  }
  if (++quiet_ < 4)
    return;
  quiet_ = 0;
  if (probe_ == probe::none)
    probe_ = probe::due;
  else // where [MS-RNDIS] has a RESET, stop() says HALT and closes (decision 0202)
    end({.channel = error::host_timeout, .farewell = true});
}

void netvsc::send_keepalive() noexcept {
  if (probe_ != probe::due || !settled())
    return;
  const std::span<std::byte> area = own_area(request_);
  const std::size_t bytes = write_rndis_keepalive(area, ++request_id_);
  const std::uint64_t transaction = next_transaction();
  switch (send_rndis(transaction, area.first(bytes), {}, {}, true)) {
  case sent::full:
    return ask_for_room();
  case sent::failed:
    return;
  case sent::yes:
    request_ = {.transaction = transaction};
    reply_type_ = rndis_type::keepalive_complete;
    probe_ = probe::asked;
    ++stats_.keepalives;
  }
}

// Whether the question under way has its answer and its memory back.
bool netvsc::settled() const noexcept {
  return nvsp_transaction_ == 0 && request_.transaction == 0 && !reply_type_;
}
// Whether, besides, no packet of either side waits for its completion.
bool netvsc::quiet() const noexcept {
  return settled() && sending_ == 0 && transfers_used_ == 0 && keepalive_.transaction == 0;
}

// --- what the lane tells its adapter ------------------------------------------------------

void netvsc::caught_up() noexcept {
  if (ticked_)
    on_tick();
}
void netvsc::speak() noexcept {
  answer_keepalive();
  send_keepalive();
}
void netvsc::served() noexcept { waits_.wake(); }
void netvsc::ended() noexcept {
  link_up_ = false;
  unwatch_host();
  waits_.wake();
}

void netvsc::on_own_completion(std::uint64_t transaction, const nvsp_message& message,
                               bool good) noexcept {
  if (transaction == nvsp_transaction_) {
    nvsp_reply_ = message;
    nvsp_transaction_ = 0;
  } else if (transaction == request_.transaction) {
    request_ = {.refused = !good};
    if (!good)
      reply_type_.reset(); // the device never saw the request
  } else if (transaction == keepalive_.transaction) {
    keepalive_ = {};
  } else {
    ++stats_.unexpected;
  }
}

void netvsc::on_control(std::uint32_t offset, std::uint32_t bytes) noexcept {
  std::array<std::byte, rndis_head_bytes> copy;
  const std::size_t copied = std::min<std::size_t>(bytes, copy.size());
  std::memcpy(copy.data(), receive_buffer_ + offset, copied);
  const auto message = parse_rndis_control(std::span(copy).first(copied));
  if (!message) {
    ++stats_.receive_malformed;
    return;
  }
  heard_ = true;
  switch (message->type) {
  case rndis_type::initialize_complete:
  case rndis_type::query_complete:
  case rndis_type::set_complete: {
    if (reply_type_ != message->type || message->request_id != request_id_)
      break;
    reply_type_.reset();
    reply_ = *message;
    const auto value = message->value.first(std::min(message->value.size(), reply_bytes_.size()));
    std::ranges::copy(value, reply_bytes_.begin());
    reply_.value = std::span(reply_bytes_).first(value.size());
    return;
  }
  case rndis_type::keepalive_complete:
    if (reply_type_ != rndis_type::keepalive_complete || message->request_id != request_id_)
      break;
    reply_type_.reset();
    probe_ = probe::none;
    // A device that is being stopped is told HALT in any case.
    if (message->status != rndis_success && stage_ == stage::running)
      end({.said = netvsc_error::refused, .farewell = true});
    return;
  case rndis_type::indicate_status:
    if (message->status == rndis_media_connect || message->status == rndis_media_disconnect)
      link_up_ = message->status == rndis_media_connect;
    else if (message->status == rndis_invalid_data)
      ++stats_.called_invalid;
    return;
  case rndis_type::keepalive:
    keepalive_id_ = message->request_id;
    keepalive_due_ = true;
    return;
  case rndis_type::halt:
    return end({.said = netvsc_error::halted});
  default:
    break;
  }
  ++stats_.unexpected;
}

} // namespace vtr::hyperv
