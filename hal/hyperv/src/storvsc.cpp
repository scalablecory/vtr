// The controller's life, and the questions that find its disks and tell what each is.
// storvsc_data.cpp sends the requests and reads the answers off the channel.
#include <algorithm>
#include <cstring>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/hyperv/storvsc.hpp>

namespace vtr::hyperv {

namespace {

// A disk that says "later" is asked again this often, this far apart: ten seconds in all.
constexpr int busy_tries = 100;
constexpr time::duration busy_pause = time::milliseconds(100);
// A disk that is replaced while open() asks about it is asked everything again, so often.
constexpr int rounds_max = 8;

bool usable(const lease& scratch, std::size_t bytes) noexcept {
  return scratch.capacity() >= bytes &&
         reinterpret_cast<std::uintptr_t>(scratch.storage()) % alignof(std::uint32_t) == 0;
}

} // namespace

storvsc::storvsc(exec::executor& executor, vmbus& bus, vmbus_interrupts& interrupts) noexcept
    : ex_(&executor), bus_(&bus), interrupts_(&interrupts), channel_(executor) {
  timer_.owner = this;
  timer_.on_fire = [](exec::timer* timer) noexcept {
    static_cast<tick_timer*>(timer)->owner->tick();
  };
}

storvsc::~storvsc() {
  VTR_ASSERT(waits_.empty());
  ex_->disarm(timer_);
  // Nothing says when the host is done with these.
  table_.for_each_live([](slot& each) {
    VTR_ASSERT(each.state != io::slot_state::pending);
    (void)each.buffer.detach();
  });
  if (destroyed_ != nullptr)
    *destroyed_ = true;
}

// --- starting and stopping --------------------------------------------------------------

// Sends one set-up packet and waits for its answer. Nothing if canceled.
task<std::optional<storage_reply>> storvsc::step(storage_operation operation, std::uint16_t word,
                                                 io::cancel_token token) {
  ++steps_;
  step_answered_ = false;
  const storage_packet packet = write_storage_step(operation, word);
  // Nothing else is sent while the controller starts, so a full ring is a host that reads
  // nothing.
  if (send({.completion_requested = true, .transaction = step_transaction(), .payload = packet}) ==
      sent::full)
    break_channel(error::host_unreachable);
  const wait_outcome outcome = co_await waits_.until(
      *ex_, [this]() noexcept { return step_answered_ || failed_.has_value(); },
      ex_->now() + config_.reply_timeout, token);
  if (outcome == wait_outcome::canceled)
    co_return std::nullopt;
  if (channel_broken_)
    raise<io_failure>(*channel_broken_);
  if (outcome == wait_outcome::timed_out)
    raise<io_failure>(error::host_timeout);
  if (!reply_)
    raise<protocol_failure>(storvsc_error::bad_reply);
  co_return reply_;
}

task<bool> storvsc::start(channel_offer offer, lease rings, storvsc_config config,
                          io::cancel_token token) {
  VTR_ASSERT(config.valid());
  if (stage_ != stage::idle)
    raise<state_conflict>(error::channel_in_use);
  // While the channel opens the controller is still idle, and the bus refuses a second start:
  // that one must not have written anything here.
  const bool opened =
      co_await bus_->open(channel_, offer, std::move(rings),
                          {.vp = config.vp, .out_ring_bytes = config.out_ring_bytes}, token);
  if (!opened)
    co_return false;
  // From here on there is something for stop() to undo.
  config_ = config;
  offer_ = offer.serial;
  stage_ = stage::starting;
  interrupts_->attach(channel_);

  std::size_t proposed = 0;
  storage_operation next = storage_operation::begin_initialization;
  while (stage_ == stage::starting) {
    const bool proposes = next == storage_operation::query_version;
    const std::uint16_t word = proposes ? std::to_underlying(storage_versions[proposed]) : 0;
    const std::optional<storage_reply> reply = co_await step(next, word, token);
    if (!reply)
      co_return false;
    if (proposes && reply->status != 0) {
      if (++proposed == storage_versions.size())
        raise<io_failure>(storvsc_error::no_version);
      continue;
    }
    if (reply->status != 0)
      raise<io_failure>(storvsc_error::refused);
    switch (next) {
    case storage_operation::begin_initialization:
      next = storage_operation::query_version;
      break;
    case storage_operation::query_version:
      if (reply->version != word)
        raise<protocol_failure>(storvsc_error::bad_reply);
      version_ = storage_versions[proposed];
      next = storage_operation::query_properties;
      break;
    case storage_operation::query_properties:
      max_transfer_ = std::min(reply->max_transfer_bytes, storvsc_transfer_max);
      max_transfer_ -= max_transfer_ % static_cast<std::uint32_t>(shared_page_bytes);
      if (max_transfer_ == 0)
        raise<protocol_failure>(storvsc_error::bad_reply);
      next = storage_operation::end_initialization;
      break;
    default:
      ++session_;
      stage_ = stage::running;
    }
  }
  co_return true;
}

task<lease> storvsc::stop() {
  // One that was lost has its memory back once the host says so after all, or forgets the guest.
  const bool again = stage_ == stage::lost;
  if (stage_ == stage::idle || (again && bus_->withheld_pages() != 0))
    co_return lease{};
  // Its frame first: without memory for it, nothing has begun.
  task<lease> closing = bus_->close(channel_);
  if (!again) {
    stage_ = stage::stopping;
    // Longer than any other wait: what is in flight may be writes.
    (void)co_await waits_.until(
        *ex_, [this]() noexcept { return table_.in_use() == 0 || channel_broken_.has_value(); },
        ex_->now() + config_.drain_timeout, {});
    if (table_.in_use() != 0)
      fail(io::error::timed_out);
    // poll() tells those that wait.
    (void)co_await waits_.until(*ex_, [this]() noexcept { return !any_pending(); },
                                time::instant::max(), {});
    stage_ = stage::closing;
    interrupts_->detach(channel_);
  }
  lease rings;
  bool returned = true;
  try {
    rings = co_await std::move(closing);
  } catch (const io_failure&) {
    returned = false;
  }
  ex_->disarm(timer_);
  if (!returned && bus_->offered(offer_)) {
    stage_ = stage::lost;
    raise<io_failure>(error::host_timeout);
  }
  // The host is done with the channel, and so with every request in it; or the channel is gone
  // and the host does not say so, and what it had stays its own.
  table_.for_each_live([this, returned](slot& each) {
    if (!returned)
      (void)each.buffer.detach();
    (void)table_.complete(table_.id_of(each), 0);
  });
  failed_.reset();
  channel_broken_.reset();
  some_due_ = false;
  step_answered_ = true;
  stage_ = stage::idle;
  co_return rings;
}

bool storvsc::any_pending() noexcept {
  bool any = false;
  table_.for_each_live([&any](slot& each) { any |= each.state == io::slot_state::pending; });
  return any;
}

// --- questions about disks --------------------------------------------------------------

io::result<bool> storvsc::question_ops::submit(storvsc& controller, slot& which,
                                               const params_type& params) noexcept {
  if (const auto no = controller.refusal())
    return std::unexpected(*no);
  which.payload.command = params.command;
  which.payload.disk = params.disk;
  which.payload.address = params.address;
  which.payload.what = kind::question;
  return controller.submit(which);
}
storvsc::answer storvsc::question_ops::finish(storvsc&, slot& which) noexcept {
  if (which.result < 0)
    return {.error = static_cast<io::error>(-which.result), .buffer = buffer_of(which)};
  return {.verdict = static_cast<scsi_verdict>(which.flags),
          .bytes = static_cast<std::uint32_t>(which.result),
          .buffer = buffer_of(which)};
}

// The answer to `command`, whose data goes to the start of `buffer`. One that says "later" is
// asked again for a while; the last such answer is returned.
task<storvsc::answer> storvsc::ask(scsi_command command, storvsc_disk* disk, scsi_address address,
                                   lease buffer, io::cancel_token token) {
  buffer.clear();
  for (int tries = 1;; ++tries) {
    answer got = co_await io::slot_awaiter<question_ops>(*this, std::move(buffer),
                                                         {command, disk, address}, token);
    if (got.error == io::error::no_buffer_space) {
      got.error.reset();
      got.verdict = scsi_verdict::busy;
    }
    if (got.error || got.verdict != scsi_verdict::busy || tries == busy_tries)
      co_return got;
    buffer = std::move(got.buffer);
    const auto slept = co_await ex_->sleep_for(busy_pause, token);
    if (!slept)
      co_return answer{.error = slept.error(), .buffer = std::move(buffer)};
  }
}

task<std::optional<std::size_t>> storvsc::find_disks(std::uint8_t target,
                                                     std::span<std::uint8_t> out, lease scratch,
                                                     io::cancel_token token) {
  if (!usable(scratch, 16))
    raise<invalid_argument>(error::bad_shared_memory);
  // 256 units, and as much again as one of them.
  const std::uint32_t room = std::min<std::uint32_t>(scratch.capacity(), 257 * 8) & ~7u;
  const answer got =
      co_await ask(scsi_report_luns(room), nullptr, {.target = target}, std::move(scratch), token);
  if (got.error == io::error::canceled)
    co_return std::nullopt;
  if (got.error)
    io::raise_block_failure(*got.error);
  if (got.verdict == scsi_verdict::gone)
    co_return 0;
  if (got.verdict != scsi_verdict::good)
    raise<io_failure>(got.verdict == scsi_verdict::busy ? storvsc_error::not_ready
                                                        : storvsc_error::command_failed);
  // A private copy: the host could go on writing to the scratch.
  std::array<std::byte, 257 * 8> copy;
  std::memcpy(copy.data(), got.buffer.storage(), got.bytes);
  const auto found = parse_report_luns(std::span(copy).first(got.bytes), out);
  if (!found)
    raise<protocol_failure>(storvsc_error::bad_reply);
  co_return *found;
}

storvsc_disk::~storvsc_disk() {
  controller_->table_.for_each_live([this](storvsc::slot& each) {
    if (each.payload.disk != this)
      return;
    VTR_ASSERT(each.state != io::slot_state::pending);
    each.payload.disk = nullptr;
  });
}

task<bool> storvsc_disk::open(lease scratch, io::cancel_token token) {
  if (!usable(scratch, scsi_answer_bytes))
    raise<invalid_argument>(error::bad_shared_memory);
  storvsc& controller = *controller_;
  // What changes from here on is for another open().
  struct unless_done {
    storvsc_disk* disk;
    bool changed = std::exchange(disk->changed_, false);
    ~unless_done() { disk->changed_ |= changed; }
  } before{this};

  enum class question : std::uint8_t { kind, capacity, large_capacity, caching, done };
  scsi_capacity capacity;
  scsi_caching caching;
  std::uint32_t swaps = swaps_;
  int rounds = 0;
  for (question next = question::kind; next != question::done;) {
    scsi_command command = scsi_inquiry();
    if (next == question::kind)
      swaps = swaps_;
    if (next == question::capacity)
      command = scsi_read_capacity_10();
    else if (next == question::large_capacity)
      command = scsi_read_capacity_16();
    else if (next == question::caching)
      command = scsi_mode_sense_caching();
    storvsc::answer got =
        co_await controller.ask(command, this, address_, std::move(scratch), token);
    if (got.error == io::error::canceled)
      co_return false;
    if (got.error)
      io::raise_block_failure(*got.error);
    if (got.verdict == scsi_verdict::gone)
      raise<io_failure>(storvsc_error::no_disk);
    if (got.verdict == scsi_verdict::busy)
      raise<io_failure>(storvsc_error::not_ready);
    // A disk need not know the caching page. What is assumed of one is safe.
    if (got.verdict != scsi_verdict::good && next != question::caching)
      raise<io_failure>(storvsc_error::command_failed);
    scratch = std::move(got.buffer);
    // A private copy: the host could go on writing to the scratch.
    std::array<std::byte, scsi_answer_bytes> copy;
    std::memcpy(copy.data(), scratch.storage(), got.bytes);
    const std::span<const std::byte> answer = std::span(copy).first(got.bytes);
    switch (next) {
    case question::kind: {
      const auto kind = parse_inquiry(answer);
      if (!kind)
        raise<protocol_failure>(storvsc_error::bad_reply);
      if (*kind != scsi_device_kind::disk) {
        doubt(true);
        raise<io_failure>(*kind == scsi_device_kind::none ? storvsc_error::no_disk
                                                          : storvsc_error::not_a_disk);
      }
      next = question::capacity;
      break;
    }
    case question::capacity:
    case question::large_capacity: {
      const bool large = next == question::large_capacity;
      const auto size = large ? parse_capacity_16(answer) : parse_capacity_10(answer);
      if (!size || size->block_bytes > controller.max_transfer_)
        raise<protocol_failure>(storvsc_error::bad_reply);
      capacity = *size;
      next = size->blocks == 0 ? question::large_capacity : question::caching;
      break;
    }
    default:
      caching = parse_mode_sense(answer);
      next = question::done;
      // Some of the answers may be those of a disk that is no longer here.
      if (swaps_ != swaps) {
        if (++rounds == rounds_max)
          raise<io_failure>(storvsc_error::not_ready);
        next = question::kind;
      }
    }
  }
  if (const auto no = controller.refusal())
    io::raise_block_failure(*no);

  geometry_ = {.block_size = capacity.block_bytes,
               .block_count = capacity.blocks,
               .max_transfer_blocks = controller.max_transfer_ / capacity.block_bytes,
               .buffer_alignment = 4,
               .queue_depth = controller.depth(),
               .read_only = caching.read_only,
               .volatile_cache = caching.volatile_cache,
               .native_fua = caching.forced_writes};
  // Another channel may lead to another disk, or to a host that has lost its cache.
  if (session_ != controller.session_)
    lose();
  session_ = controller.session_;
  swaps_seen_ = swaps_;
  before.changed = false;
  co_return true;
}

} // namespace vtr::hyperv
