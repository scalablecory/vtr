// The controller's channel: requests out, and what the host says of them. What ends the
// controller is remembered in failed_, as poll() has no caller to throw to.
#include <algorithm>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/hyperv/storvsc.hpp>

namespace vtr::hyperv {

namespace {

constexpr int packets_per_poll = 64;
constexpr std::uint8_t repeats_max = 8;        // of one command: a disk says a few things at most
constexpr std::uint32_t ticks_per_timeout = 4; // so a timeout is late by one of these at most
constexpr std::uint32_t step_index = 0xffff'ffff; // a set-up packet's transaction, not a slot's
static_assert(storvsc_requests < step_index);

// The descriptor of a packet with data: one range of the guest's memory, as its length, the
// offset in its first page, and the numbers of the pages it touches.
class page_range {
public:
  static constexpr std::size_t pages_max = storvsc_transfer_max / shared_page_bytes + 1;
  static constexpr std::size_t bytes_max = 8 * (2 + pages_max);

  explicit page_range(std::span<const std::byte> memory) noexcept {
    const auto address = reinterpret_cast<std::uintptr_t>(memory.data());
    const std::uint64_t offset = address % shared_page_bytes;
    const std::uint64_t pages =
        (offset + memory.size() + shared_page_bytes - 1) / shared_page_bytes;
    VTR_ASSERT(!memory.empty() && pages <= pages_max);
    words_[0] = std::uint64_t{1} << 32; // the count of ranges
    words_[1] = memory.size() | offset << 32;
    for (std::uint64_t i = 0; i < pages; ++i)
      words_[2 + i] = address / shared_page_bytes + i;
    used_ = 2 + pages;
  }
  [[nodiscard]] std::span<const std::byte> bytes() const noexcept {
    return std::as_bytes(std::span(words_).first(used_));
  }

private:
  std::array<std::uint64_t, 2 + pages_max> words_; // as far as used_
  std::size_t used_;
};

// The data's place in a request's lease.
std::span<const std::byte> data_of(const lease& buffer, const scsi_command& command) noexcept {
  const std::byte* const from =
      command.direction == scsi_direction::read ? buffer.spare().data() : buffer.bytes().data();
  return {from, command.transfer_bytes};
}

io::error error_of(scsi_verdict verdict) noexcept {
  switch (verdict) {
  case scsi_verdict::busy:
    return io::error::no_buffer_space;
  case scsi_verdict::replaced:
  case scsi_verdict::gone:
    return io::error::not_connected;
  case scsi_verdict::read_only:
    return io::error::read_only;
  case scsi_verdict::out_of_range:
    return io::error::out_of_range;
  case scsi_verdict::timed_out:
    return io::error::timed_out;
  default:
    return io::error::io_failure;
  }
}

constexpr std::int64_t failure_of(io::error why) noexcept {
  return -static_cast<std::int64_t>(why);
}

} // namespace

// --- sending ----------------------------------------------------------------------------

std::uint64_t storvsc::step_transaction() const noexcept {
  return io::op_id{step_index, static_cast<std::uint32_t>(steps_)}.pack();
}

// The requests of the largest size that the ring holds: those the controller surely takes.
std::uint32_t storvsc::depth() const noexcept {
  const std::size_t fit =
      channel_.packet_max() / packet_bytes(page_range::bytes_max, storage_packet_bytes);
  return static_cast<std::uint32_t>(std::clamp<std::size_t>(fit, 1, storvsc_requests));
}

storvsc::sent storvsc::send(const outgoing_packet& packet) noexcept {
  try {
    return channel_.try_send(packet) ? sent::yes : sent::full;
  } catch (const failure& broken) {
    break_channel(broken.domain() == &hyperv_errors ? static_cast<error>(broken.detail())
                                                    : error::other_status);
    return sent::failed;
  }
}

// Sends a request's command. Every time it goes by another number, so that an answer to what
// it was before, given twice, is not taken for this one's.
storvsc::sent storvsc::dispatch(slot& which) noexcept {
  request& what = which.payload;
  which.generation = std::max(1u, which.generation + 1);
  if (what.disk != nullptr)
    what.doubts = what.disk->doubts_;
  const storage_packet packet = write_storage_command(what.address, what.command);
  outgoing_packet out{
      .completion_requested = true, .transaction = table_.id_of(which).pack(), .payload = packet};
  if (what.command.transfer_bytes == 0)
    return send(out);
  const page_range data(data_of(which.buffer, what.command));
  out.type = packet_type::gpa_direct;
  out.descriptor = data.bytes();
  return send(out);
}

io::result<bool> storvsc::submit(slot& which) noexcept {
  which.payload.tick = tick_;
  if (dispatch(which) == sent::full)
    return std::unexpected(io::error::no_buffer_space);
  if (!timer_.armed())
    ex_->arm(timer_, ex_->now() + time::duration{config_.request_timeout.ns / ticks_per_timeout});
  return false; // sent, or perhaps sent: either way the host may have the lease
}

// Why no request can be sent, if that is so.
std::optional<io::error> storvsc::refusal() noexcept {
  if (stage_ != stage::running)
    return io::error::closed;
  if (!failed_ && channel_.ended())
    break_channel(error::channel_ended);
  return failed_;
}
std::optional<io::error> storvsc_disk::refusal() const noexcept {
  if (const auto no = controller_->refusal())
    return no;
  if (session_ != controller_->session_)
    return io::error::closed;
  return swaps_ != swaps_seen_ ? std::optional(io::error::not_connected) : std::nullopt;
}

// The writes completed and not flushed are lost, as far as anyone can tell.
void storvsc_disk::lose() noexcept {
  if (writes_ == settled_)
    return;
  ++losses_;
  settled_ = writes_;
  lost_through_ = writes_;
}
// The cache may have been emptied, and with `swapped` this may be another disk, or none.
void storvsc_disk::doubt(bool swapped) noexcept {
  ++doubts_;
  swaps_ += swapped ? 1 : 0;
  lose();
}

io::result<bool> storvsc::transfer_ops::submit(storvsc_disk& disk, slot& which,
                                               const params_type& params) noexcept {
  if (const auto no = disk.refusal())
    return std::unexpected(*no);
  const io::block_geometry& geometry = disk.geometry_;
  request& what = which.payload;
  what.disk = &disk;
  what.address = disk.address_;
  what.what = params.what;
  if (params.what == kind::read) {
    const auto bytes = io::check_block_read(geometry, params.lba, params.count, which.buffer);
    if (!bytes)
      return std::unexpected(bytes.error());
    what.bytes = *bytes;
    what.command = scsi_read(params.lba, params.count, *bytes);
  } else {
    const auto count = io::check_block_write(geometry, params.lba, which.buffer);
    if (!count)
      return std::unexpected(count.error());
    const bool durable = params.option == io::block_write::fua;
    what.bytes = which.buffer.size();
    what.forced = durable && geometry.native_fua;
    what.flush_after = durable && !geometry.native_fua;
    what.command = scsi_write(params.lba, *count, what.bytes, what.forced);
  }
  return disk.controller_->submit(which);
}
io::completion<std::size_t> storvsc::transfer_ops::finish(storvsc_disk&, slot& which) noexcept {
  if (which.result < 0)
    return {std::unexpected(static_cast<io::error>(-which.result)), buffer_of(which)};
  if (which.payload.what == kind::read)
    which.buffer.commit(which.payload.bytes);
  return {static_cast<std::size_t>(which.result), buffer_of(which)};
}

io::result<bool> storvsc::flush_ops::submit(storvsc_disk& disk, slot& which,
                                            const params_type&) noexcept {
  if (const auto no = disk.refusal())
    return std::unexpected(*no);
  which.payload.disk = &disk;
  which.payload.address = disk.address_;
  which.payload.what = kind::flush;
  ask_flush(which.payload, disk);
  return disk.controller_->submit(which);
}
io::outcome<void> storvsc::flush_ops::finish(storvsc_disk&, slot& which) noexcept {
  if (which.result < 0)
    return std::unexpected(static_cast<io::error>(-which.result));
  return {};
}

void storvsc::ask_flush(request& what, const storvsc_disk& disk) noexcept {
  what.command = scsi_synchronize_cache();
  what.covers = disk.writes_;
  what.reported = disk.reported_;
}

// --- failing ----------------------------------------------------------------------------

void storvsc::fail(io::error why) noexcept {
  if (!failed_)
    failed_ = why;
  waits_.wake();
}
void storvsc::break_channel(error why) noexcept {
  if (!channel_broken_)
    channel_broken_ = why;
  fail(why == error::channel_ended ? io::error::not_connected : io::error::io_failure);
}

// One request that waited too long fails them all: the host may still carry it out, and then
// nothing else may have been written in its place.
void storvsc::tick() noexcept {
  ++tick_;
  if (table_.in_use() == 0 || failed_)
    return;
  bool late = false;
  table_.for_each_live([&](slot& each) { late |= tick_ - each.payload.tick > ticks_per_timeout; });
  if (late)
    return fail(io::error::timed_out);
  ex_->arm(timer_, ex_->now() + time::duration{config_.request_timeout.ns / ticks_per_timeout});
}

// Tells those that wait for a request that the controller failed. The lease of one the host
// may have stays here, until its completion or stop().
bool storvsc::fail_requests(const bool& destroyed) noexcept {
  for (bool any = false;; any = true) {
    slot* next = nullptr;
    table_.for_each_live([&next](slot& each) {
      if (next == nullptr && (each.state == io::slot_state::pending || each.payload.due))
        next = &each;
    });
    if (next == nullptr)
      return any;
    stats_.failed += next->payload.what == kind::question ? 0 : 1;
    const io::op_id id = table_.id_of(*next);
    const bool ours = std::exchange(next->payload.due, false);
    const std::coroutine_handle<> waiter = ours
                                               ? table_.complete(id, failure_of(*failed_))
                                               : table_.complete_retained(id, failure_of(*failed_));
    if (waiter)
      waiter.resume();
    if (destroyed)
      return true;
  }
}

// --- receiving --------------------------------------------------------------------------

bool storvsc::poll() noexcept {
  const auto active = [this]() noexcept {
    return stage_ == stage::starting || stage_ == stage::running || stage_ == stage::stopping;
  };
  if (!active())
    return false;
  // What is resumed here may destroy the controller.
  bool destroyed = false;
  destroyed_ = &destroyed;
  bool progress = !channel_broken_ && serve(destroyed);
  if (!destroyed && failed_ && active())
    progress |= fail_requests(destroyed);
  if (destroyed)
    return true;
  destroyed_ = nullptr;
  waits_.wake();
  return progress;
}

bool storvsc::serve(const bool& destroyed) noexcept {
  if (channel_.ended()) {
    break_channel(error::channel_ended);
    return true;
  }
  // Longer than any packet of the versions spoken; the channel drops one that does not fit.
  alignas(8) std::array<std::byte, 2 * storage_packet_bytes> memory;
  int packets = 0;
  while (packets < packets_per_poll && !channel_broken_ && stage_ != stage::closing) {
    std::optional<incoming_packet> packet;
    try {
      packet = channel_.try_receive(memory);
    } catch (const failure& broken) {
      break_channel(broken.domain() == &hyperv_errors ? static_cast<error>(broken.detail())
                                                      : error::other_status);
    }
    if (!packet)
      break;
    ++packets;
    on_packet(*packet);
    if (destroyed)
      return true;
  }
  const bool room = some_due_ && !failed_ && resend();
  return packets != 0 || room || channel_broken_.has_value();
}

// Sends what found no room in the ring before. True if there may be room for more of it.
bool storvsc::resend() noexcept {
  some_due_ = false;
  table_.for_each_live([this](slot& each) {
    if (each.payload.due) {
      each.payload.due = dispatch(each) == sent::full;
      some_due_ |= each.payload.due;
    }
  });
  return some_due_ &&
         channel_.request_space(packet_bytes(page_range::bytes_max, storage_packet_bytes));
}

void storvsc::on_packet(const incoming_packet& packet) noexcept {
  if (packet.type == packet_type::completion)
    return on_completion(packet);
  const storage_operation what = storage_operation_of(packet.payload);
  if (packet.type == packet_type::in_band &&
      (what == storage_operation::enumerate_bus || what == storage_operation::remove_device))
    ++bus_changes_;
  else
    ++stats_.unexpected;
}

void storvsc::on_completion(const incoming_packet& packet) noexcept {
  if (packet.transaction == step_transaction() && !step_answered_) {
    step_answered_ = true;
    reply_ = parse_storage_reply(packet.payload);
    return;
  }
  slot* const which = table_.lookup(io::op_id::unpack(packet.transaction));
  if (which == nullptr || which->payload.due) {
    ++stats_.unexpected;
    return;
  }
  on_result(*which, packet);
}

void storvsc::on_result(slot& which, const incoming_packet& packet) noexcept {
  const std::optional<scsi_result> result = parse_scsi_result(packet.payload);
  if (!result) {
    ++stats_.unexpected;
    return finish(which, failure_of(io::error::io_failure), scsi_verdict::failed);
  }
  request& what = which.payload;
  const scsi_verdict verdict = judge(*result);
  const bool question = what.what == kind::question;
  if (result->adapter == 1 && result->disk == 0 && result->host_status != 0)
    ++stats_.contradictory;
  if (storvsc_disk* const disk = what.disk; disk != nullptr && verdict != scsi_verdict::good) {
    disk->last_failure_ = *result;
    switch (verdict) {
    case scsi_verdict::reset:
      disk->doubt(false);
      break;
    case scsi_verdict::changed:
    case scsi_verdict::out_of_range:
      disk->changed_ = true;
      break;
    case scsi_verdict::replaced:
    case scsi_verdict::gone:
      disk->doubt(true);
      break;
    case scsi_verdict::read_only:
      disk->geometry_.read_only |= what.what == kind::write;
      break;
    default:
      break;
    }
  }
  if (verdict == scsi_verdict::good)
    return on_done(which, result->transferred);
  const bool not_carried_out = verdict == scsi_verdict::attention ||
                               verdict == scsi_verdict::reset || verdict == scsi_verdict::changed ||
                               (verdict == scsi_verdict::replaced && question);
  if (not_carried_out && which.state == io::slot_state::pending && what.repeats < repeats_max) {
    ++what.repeats;
    ++stats_.repeated;
    what.due = dispatch(which) == sent::full;
    some_due_ |= what.due;
    return;
  }
  finish(which, question ? 0 : failure_of(error_of(verdict)), verdict);
}

// The host has carried out a command.
void storvsc::on_done(slot& which, std::uint32_t transferred) noexcept {
  request& what = which.payload;
  constexpr scsi_verdict good = scsi_verdict::good;
  if (what.what == kind::question)
    return finish(which, std::min(transferred, what.command.transfer_bytes), good);
  storvsc_disk* const disk = what.disk;
  if (what.command.direction == scsi_direction::none) { // a flush, or the one after a write
    if (disk != nullptr) {
      disk->settled_ = std::max(disk->settled_, what.covers);
      if (disk->losses_ != what.reported) {
        // Told, if someone hears it, and was to flush all that was lost.
        if (what.what == kind::flush && which.state == io::slot_state::pending &&
            what.covers >= disk->lost_through_)
          disk->reported_ = disk->losses_;
        return finish(which, failure_of(io::error::io_failure), scsi_verdict::failed);
      }
    }
    return finish(which, what.bytes, good);
  }
  bool doubtful = false;
  if (what.what == kind::write && disk != nullptr && !what.forced) {
    // It may have been carried out before what was heard since it was sent: in the cache that
    // was emptied, or on the disk that was here before, whatever cache that one had.
    doubtful = what.doubts != disk->doubts_;
    if (disk->geometry_.volatile_cache || doubtful)
      ++disk->writes_;
    if (doubtful)
      disk->lose();
  }
  if (transferred != what.bytes) {
    ++stats_.short_transfers;
    return finish(which, failure_of(io::error::io_failure), scsi_verdict::failed);
  }
  if (what.flush_after && disk != nullptr && which.state == io::slot_state::pending) {
    if (doubtful)
      return finish(which, failure_of(io::error::io_failure), scsi_verdict::failed);
    ask_flush(what, *disk);
    what.reported = disk->losses_; // what others lost before is for flush() to tell
    what.due = dispatch(which) == sent::full;
    some_due_ |= what.due;
    return;
  }
  finish(which, what.bytes, good);
}

// The host has completed a request for good. What this resumes may destroy the controller.
void storvsc::finish(slot& which, std::int64_t result, scsi_verdict verdict) noexcept {
  const kind what = which.payload.what;
  if (which.state == io::slot_state::pending && what != kind::question) {
    if (result < 0)
      ++stats_.failed;
    else
      ++(what == kind::read ? stats_.reads : what == kind::write ? stats_.writes : stats_.flushes);
  }
  const std::coroutine_handle<> waiter =
      table_.complete(table_.id_of(which), result, static_cast<std::uint32_t>(verdict));
  if (waiter)
    waiter.resume();
}

} // namespace vtr::hyperv
