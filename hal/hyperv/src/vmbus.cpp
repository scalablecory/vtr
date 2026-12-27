// What callers ask of the bus. Nothing here posts to the host: these set state that
// vmbus_poll.cpp acts on, and wait for it to change.
#include <algorithm>
#include <cstring>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/hyperv/vmbus.hpp>

namespace vtr::hyperv {

namespace {

// Raises for a message that could not be posted.
[[noreturn]] void raise_post_failure(std::uint16_t status) {
  raise<io_failure>(status == detail::status_insufficient_buffers ? error::host_unreachable
                                                                  : detail::status_error(status));
}

bool whole_pages(std::size_t bytes) noexcept { return bytes % shared_page_bytes == 0; }

} // namespace

// Lets go of a share its coroutine did not come to own, however the coroutine ends.
class vmbus::share_guard {
public:
  share_guard(vmbus& bus, gpadl_slot& share) noexcept : bus_(&bus), share_(&share) {}
  share_guard(const share_guard&) = delete;
  share_guard& operator=(const share_guard&) = delete;
  ~share_guard() {
    if (share_ != nullptr)
      bus_->let_go(*share_);
  }
  void dismiss() noexcept { share_ = nullptr; }

private:
  vmbus* bus_;
  gpadl_slot* share_;
};

// The same for a channel that did not come to be open.
class vmbus::open_guard {
public:
  open_guard(vmbus& bus, vmbus_channel& channel) noexcept : bus_(&bus), channel_(&channel) {}
  open_guard(const open_guard&) = delete;
  open_guard& operator=(const open_guard&) = delete;
  ~open_guard() {
    if (channel_ == nullptr)
      return;
    gpadl_slot& rings = *channel_->rings_;
    bus_->separate(*channel_);
    bus_->let_go(rings);
  }
  void dismiss() noexcept { channel_ = nullptr; }

private:
  vmbus* bus_;
  vmbus_channel* channel_;
};

vmbus::vmbus(exec::executor& executor, port_ref hypercalls, std::span<offer_slot> offers,
             std::span<gpadl_slot> gpadls, io::op_page_source more) noexcept
    : ex_(&executor), port_(hypercalls), offers_(offers, more), gpadls_(gpadls, more) {
  for (offer_slot& slot : offers_)
    VTR_ASSERT(!slot.live);
  for (gpadl_slot& share : gpadls_)
    VTR_ASSERT(share.state == stage::free);
}

vmbus::~vmbus() {
  VTR_ASSERT(waits_.empty());
  for (gpadl_slot& share : gpadls_) {
    const bool ours = share.state == stage::free || share.state == stage::refused ||
                      share.state == stage::returned ||
                      (share.state == stage::posting && share.pages_posted == 0);
    if (!ours) { // the host may still write to it
      (void)share.memory.detach();
      (void)share.named.detach();
    }
    share = {};
  }
  for (offer_slot& slot : offers_) {
    VTR_ASSERT(slot.channel == nullptr);
    slot = {};
  }
}

bool vmbus::waited_for() const noexcept {
  for (const offer_slot& slot : offers_)
    if (slot.channel != nullptr)
      return true;
  return !waits_.empty();
}

auto vmbus::until(auto condition, time::duration timeout, io::cancel_token token) noexcept {
  return waits_.until(*ex_, condition, ex_->now() + timeout, token);
}

void vmbus::ask(request what) noexcept {
  request_ = what;
  answered_ = false;
  request_status_ = 0;
  reply_.reset();
  busy_posts_ = 0;
  retry_at_ = time::instant::min();
  due_ = true;
}

// After a wait for the answer to a contact: whether the version was agreed. phase_ is
// connected then, idle if another version may be proposed, else lost.
bool vmbus::contacted(wait_outcome outcome) {
  // Not posted, it will not be answered either.
  contact_owed_ = outcome != wait_outcome::ready && request_ != request::contact;
  if (outcome != wait_outcome::ready) {
    phase_ = contact_owed_ ? phase::lost : phase::idle;
    request_ = request::none;
    if (outcome == wait_outcome::timed_out)
      raise<io_failure>(error::host_timeout);
    return false;
  }
  phase_ = phase::idle;
  if (request_status_ != 0) {
    if (static_cast<error>(request_status_) != error::invalid_connection_id)
      raise_post_failure(request_status_);
    return false;
  }
  if (!reply_->supported)
    return false;
  if (reply_->contact_state != 0)
    raise<io_failure>(error::contact_refused);
  if (version_ >= vmbus_version::v5_0) {
    if (!reply_->connection) {
      phase_ = phase::lost;
      raise<protocol_failure>(error::bad_version_reply);
    }
    connection_ = *reply_->connection;
  }
  phase_ = phase::connected;
  return true;
}

task<std::optional<vmbus_version>> vmbus::connect(vmbus_config config, io::cancel_token token) {
  VTR_ASSERT(config.valid());
  if (phase_ != phase::idle)
    raise<state_conflict>(error::bus_connected);
  reply_timeout_ = config.reply_timeout;
  unload_timeout_ = config.unload_timeout;
  contact_vp_ = config.vp;
  bool heard = false; // some version was answered: there is a VMBus
  for (const vmbus_version proposed : config.versions) {
    version_ = proposed;
    connection_ = proposed >= vmbus_version::v5_0 ? vmbus_contact_connection : vmbus_connection;
    phase_ = phase::contacting;
    ask(request::contact);
    const wait_outcome outcome =
        co_await until([this]() noexcept { return answered_; }, reply_timeout_, token);
    if (contacted(outcome))
      break;
    if (outcome == wait_outcome::canceled)
      co_return std::nullopt;
    heard = heard || request_status_ == 0;
  }
  if (phase_ != phase::connected)
    raise<io_failure>(heard ? error::no_common_version : error::no_vmbus);

  ask(request::offers);
  const wait_outcome outcome =
      co_await until([this]() noexcept { return answered_; }, reply_timeout_, token);
  if (outcome == wait_outcome::canceled)
    co_return std::nullopt;
  if (outcome == wait_outcome::timed_out)
    raise<io_failure>(error::host_timeout);
  if (request_status_ != 0)
    raise_post_failure(request_status_);
  co_return version_;
}

task<bool> vmbus::disconnect(io::cancel_token token) {
  if (phase_ == phase::connected || phase_ == phase::lost) {
    phase_ = phase::unloading;
    ask(request::unload);
    for (offer_slot& slot : offers_)
      if (slot.channel != nullptr)
        slot.channel->end();
  } else if (phase_ != phase::unloading) {
    co_return true;
  }
  const wait_outcome outcome =
      co_await until([this]() noexcept { return answered_; }, unload_timeout_, token);
  if (outcome == wait_outcome::canceled)
    co_return false;
  if (outcome == wait_outcome::timed_out)
    raise<io_failure>(error::host_timeout);
  if (request_status_ != 0) {
    phase_ = phase::lost;
    raise_post_failure(request_status_);
  }
  co_return true;
}

std::optional<channel_offer> vmbus::find_offer(const guid& type, unsigned index) const noexcept {
  for (const offer_slot& slot : offers_)
    if (slot.live && !slot.rescinded && slot.offer.subchannel == 0 && slot.offer.type == type &&
        index-- == 0)
      return slot.offer;
  return std::nullopt;
}

bool vmbus::offered(std::uint32_t serial) const noexcept {
  return std::ranges::any_of(offers_, [serial](const offer_slot& slot) noexcept {
    return slot.live && !slot.rescinded && slot.offer.serial == serial;
  });
}

task<std::optional<channel_offer>>
vmbus::wait_offer(guid type, unsigned index, time::instant deadline, io::cancel_token token) {
  (void)co_await waits_.until(
      *ex_, [&]() noexcept { return find_offer(type, index).has_value(); }, deadline, token);
  co_return find_offer(type, index);
}

offer_slot& vmbus::live_offer(const channel_offer& offer) {
  if (phase_ != phase::connected)
    raise<state_conflict>(error::bus_not_connected);
  for (offer_slot& slot : offers_)
    if (slot.live && !slot.rescinded && slot.offer.serial == offer.serial) {
      // The host still has the channel open, and would keep what is shared with it now.
      if (slot.wedged)
        raise<state_conflict>(error::channel_in_use);
      return slot;
    }
  raise<state_conflict>(error::offer_gone);
}

gpadl_slot& vmbus::begin_share(offer_slot& offer, lease memory) {
  const std::size_t bytes = memory.capacity();
  if (bytes == 0 || !whole_pages(bytes) || bytes / shared_page_bytes > gpadl_pages_max ||
      !whole_pages(reinterpret_cast<std::uintptr_t>(memory.storage())))
    raise<invalid_argument>(error::bad_shared_memory);
  const auto found = std::ranges::find(gpadls_, stage::free, &gpadl_slot::state);
  gpadl_slot* const slot = found != gpadls_.end() ? &*found : gpadls_.grow();
  if (slot == nullptr)
    raise<out_of_space>(error::too_many_shares);
  const auto taken = [&](std::uint32_t id) noexcept {
    return id == 0 || std::ranges::any_of(gpadls_, [id](const gpadl_slot& other) noexcept {
             return other.state != stage::free && other.id == id;
           });
  };
  while (taken(next_id_))
    ++next_id_;
  *slot = {.memory = std::move(memory),
           .offer = &offer,
           .id = next_id_++,
           .pages = static_cast<std::uint32_t>(bytes / shared_page_bytes),
           .state = stage::posting,
           .owned = true};
  ++offer.shares;
  due_ = true;
  return *slot;
}

// Waits until the host has taken the memory. False if canceled.
task<bool> vmbus::created(gpadl_slot& share, io::cancel_token token) {
  const wait_outcome outcome = co_await until(
      [this, &share]() noexcept {
        return (share.state != stage::posting && share.state != stage::creating) ||
               share.offer->rescinded || phase_ != phase::connected;
      },
      reply_timeout_, token);
  if (outcome == wait_outcome::canceled)
    co_return false;
  if (outcome == wait_outcome::timed_out)
    raise<io_failure>(error::host_timeout);
  if (share.offer->rescinded || phase_ != phase::connected)
    raise<state_conflict>(error::offer_gone);
  if (share.state == stage::stuck)
    raise<io_failure>(error::host_unreachable);
  if (share.state == stage::refused)
    raise<io_failure>(error::share_refused);
  co_return true;
}

task<bool> vmbus::open(vmbus_channel& channel, channel_offer offer, lease rings,
                       open_options options, io::cancel_token token) {
  VTR_ASSERT(options.user.size() <= open_user_bytes);
  offer_slot& slot = live_offer(offer);
  if (channel.offer_ != nullptr || slot.channel != nullptr || slot.open != opening::none)
    raise<state_conflict>(error::channel_in_use);
  const std::span<std::byte> memory(rings.storage(), rings.capacity());
  const std::size_t out_bytes = options.out_ring_bytes;
  if (!whole_pages(out_bytes) || out_bytes < 2 * shared_page_bytes ||
      memory.size() < out_bytes + 2 * shared_page_bytes)
    raise<invalid_argument>(error::bad_shared_memory);
  gpadl_slot& share = begin_share(slot, std::move(rings));

  // The host sees the rings' headers once poll() posts the first message about them.
  channel.out_.emplace(memory.first(out_bytes));
  channel.in_.emplace(memory.subspan(out_bytes));
  channel.port_ = port_;
  channel.relid_ = slot.offer.relid;
  channel.connection_ = slot.offer.connection;
  channel.requests_ = 0;
  channel.unsignaled_ = false;
  channel.bus_ = this;
  channel.rings_ = &share;
  channel.rings_id_ = share.id;
  channel.offer_ = &slot;
  slot.channel = &channel;
  open_guard guard(*this, channel);

  const bool shared = co_await created(share, token);
  if (!shared)
    co_return false;
  slot.request = {.relid = slot.offer.relid,
                  .open_id = next_id_++,
                  .gpadl = share.id,
                  .target_vp = options.vp,
                  .in_ring_page = static_cast<std::uint32_t>(out_bytes / shared_page_bytes)};
  if (!options.user.empty())
    std::memcpy(slot.request.user.data(), options.user.data(), options.user.size());
  slot.open = opening::due;
  due_ = true;
  const wait_outcome outcome = co_await until(
      [this, &slot]() noexcept {
        return slot.open == opening::open || slot.open == opening::refused || slot.rescinded ||
               phase_ != phase::connected;
      },
      reply_timeout_, token);
  if (outcome == wait_outcome::canceled)
    co_return false;
  if (outcome == wait_outcome::timed_out)
    raise<io_failure>(error::host_timeout);
  if (slot.rescinded || phase_ != phase::connected)
    raise<state_conflict>(error::offer_gone);
  if (slot.open == opening::refused)
    raise<io_failure>(error::open_refused);
  channel.ended_.store(false, std::memory_order_release);
  guard.dismiss();
  co_return true;
}

task<lease> vmbus::close(vmbus_channel& channel, io::cancel_token token) {
  return take_back(&channel, nullptr, token);
}

task<std::optional<std::uint32_t>> vmbus::share(channel_offer offer, lease memory,
                                                io::cancel_token token) {
  gpadl_slot& share = begin_share(live_offer(offer), std::move(memory));
  share_guard guard(*this, share);
  const bool shared = co_await created(share, token);
  if (!shared)
    co_return std::nullopt;
  guard.dismiss();
  co_return share.id;
}

gpadl_slot& vmbus::owned_share(std::uint32_t id) noexcept {
  const auto share = std::ranges::find_if(gpadls_, [id](const gpadl_slot& each) noexcept {
    return each.state != stage::free && each.owned && each.id == id;
  });
  VTR_ASSERT(share != gpadls_.end());
  return *share;
}

task<lease> vmbus::unshare(std::uint32_t id, io::cancel_token token) {
  return take_back(nullptr, &owned_share(id), token);
}

void vmbus::release(std::uint32_t id) noexcept { let_go(owned_share(id)); }

// Has the host tear a share down and takes its memory: `of`, or the rings of `channel`, which it
// closes first. One frame, and no other after it, so that whoever has the task can end what it is
// about.
task<lease> vmbus::take_back(vmbus_channel* channel, gpadl_slot* of, io::cancel_token token) {
  if (channel != nullptr) {
    if (channel->offer_ == nullptr)
      co_return lease{};
    VTR_ASSERT(channel->interrupts_.load(std::memory_order_acquire) == nullptr);
    of = channel->rings_;
    separate(*channel);
  }
  gpadl_slot& share = *of;
  share_guard guard(*this, share);
  if (share.state == stage::created)
    share.state = stage::closing;
  due_ = true;
  const auto ended = [&share]() noexcept {
    return share.state == stage::returned || share.state == stage::stuck;
  };
  wait_outcome outcome = co_await until(ended, reply_timeout_, token);
  // Answered, so settle() ends the wait.
  if (outcome == wait_outcome::timed_out && share.state == stage::settling)
    outcome = co_await waits_.until(*ex_, ended, time::instant::max(), token);
  if (outcome == wait_outcome::canceled)
    co_return lease{};
  if (outcome == wait_outcome::timed_out)
    raise<io_failure>(error::host_timeout);
  if (share.state == stage::stuck)
    raise<io_failure>(error::host_unreachable);
  guard.dismiss();
  lease memory = std::move(share.memory);
  free(share);
  co_return memory;
}

// Parts a channel object from the bus. What the host still has to be told is left to poll().
void vmbus::separate(vmbus_channel& channel) noexcept {
  offer_slot& slot = *channel.offer_;
  channel.end();
  channel.offer_ = nullptr;
  channel.rings_ = nullptr;
  slot.channel = nullptr;
  // A host that rescinded the channel may never answer the OPEN: it gets a CLOSE anyway.
  if (slot.open == opening::sent && !slot.rescinded) {
    slot.open = opening::abandoned;
  } else {
    slot.close_due = slot.open == opening::open || slot.open == opening::sent;
    slot.open = opening::none;
  }
  due_ = true;
}

// The caller is done with `share`: it is freed now if it is ours, else when the host lets go.
void vmbus::let_go(gpadl_slot& share) noexcept {
  share.owned = false;
  due_ = true;
  if (share.state == stage::created)
    share.state = stage::closing;
  else if (share.state == stage::refused || share.state == stage::returned ||
           (share.state == stage::posting && share.pages_posted == 0))
    free(share);
}

void vmbus::free(gpadl_slot& share) noexcept {
  if (share.offer != nullptr)
    --share.offer->shares;
  share = {}; // releases the memory
  due_ = true;
}

void vmbus::hold(const vmbus_channel& channel, lease memory) noexcept {
  for (gpadl_slot& share : gpadls_)
    if (share.state != stage::free && share.id == channel.rings_id_) {
      VTR_ASSERT(share.named.capacity() == 0);
      share.named = std::move(memory);
      return;
    }
}

// The host has forgotten this guest.
void vmbus::take_everything_back() noexcept {
  for (gpadl_slot& share : gpadls_) {
    if (share.state == stage::free)
      continue;
    share.state = stage::returned;
    if (!share.owned)
      free(share);
  }
  for (offer_slot& slot : offers_) {
    slot.rescinded = slot.forgotten = true;
  }
  due_ = true;
}

std::size_t vmbus::withheld_pages() const noexcept {
  std::size_t pages = 0;
  for (const gpadl_slot& share : gpadls_)
    if (share.state != stage::free && !share.owned)
      pages += share.pages + share.named.capacity() / shared_page_bytes;
  return pages;
}

} // namespace vtr::hyperv
