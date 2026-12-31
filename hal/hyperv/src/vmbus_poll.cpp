// The bus's exchange with the host: poll() takes its messages, each checked against what the
// bus has in that state, and posts what callers and the host's messages made due.
#include <algorithm>
#include <cstring>
#include <vtr/hyperv/vmbus.hpp>

namespace vtr::hyperv {

namespace {

// How much one poll does before the loop's other work gets a turn.
constexpr int messages_per_poll = 32, posts_per_poll = 16;
// A host short of buffers is tried again after 1 ms, 2, 4 and so on to 256, this often.
constexpr unsigned busy_posts_max = 100, backoff_doublings_max = 8;

template <class T>
std::span<const std::byte> bytes_of(const T& sent) noexcept {
  return std::as_bytes(std::span(&sent, 1));
}

} // namespace

bool vmbus::poll() noexcept {
  bool progress = false;
  for (int i = 0; i < messages_per_poll; ++i) {
    const std::optional<message> received = take_(controller_);
    if (!received)
      break;
    handle(*received);
    progress = true;
  }
  progress |= settle();
  progress |= pump();
  if (progress)
    waits_.wake();
  return progress;
}

time::instant vmbus::next_deadline() const noexcept {
  return std::min(due_ ? retry_at_ : time::instant::max(), settle_at_);
}

// --- what the host says -----------------------------------------------------------------

void vmbus::handle(const message& received) noexcept {
  const auto heard = received.type == vmbus_message_type
                         ? decode_channel_message(received.payload())
                         : std::nullopt;
  if (!heard || !accept(*heard))
    ++unexpected_;
}

// False for a message the bus's state has no place for.
bool vmbus::accept(const host_message& heard) noexcept {
  // Posted and not answered yet.
  const bool asked = request_ == request::none && !answered_;
  if (heard.type == channel_message_type::version_response) {
    if (contact_owed_ && (phase_ == phase::lost || phase_ == phase::unloading))
      return accept_late_version(heard);
    if (phase_ != phase::contacting || !asked)
      return false;
    reply_ = heard;
    return answered_ = true;
  }
  if (heard.type == channel_message_type::unload_response) {
    if (phase_ != phase::unloading || !asked)
      return false;
    phase_ = phase::idle;
    take_everything_back();
    return answered_ = true;
  }
  if (phase_ == phase::unloading)
    return true; // the host may have sent anything before it saw the UNLOAD
  if (phase_ != phase::connected)
    return false;
  switch (heard.type) {
  case channel_message_type::offer:
    return accept_offer(heard.offer);
  case channel_message_type::offers_delivered:
    return asked && (answered_ = true);
  case channel_message_type::rescind:
    return accept_rescind(heard.relid);
  case channel_message_type::open_result:
    return accept_open_result(heard);
  case channel_message_type::gpadl_created:
    return accept_created(heard);
  case channel_message_type::gpadl_torndown:
    return accept_torndown(heard.gpadl);
  default:
    return false;
  }
}

// The answer to a contact that nobody waits for any more.
bool vmbus::accept_late_version(const host_message& heard) noexcept {
  contact_owed_ = false;
  if (!heard.supported || heard.contact_state != 0) { // there is no connection to be left
    phase_ = phase::idle;
    request_ = request::none;
    return answered_ = true;
  }
  connection_ = heard.connection.value_or(connection_);
  // Until now the host was connecting, and one that is may take no UNLOAD.
  if (phase_ == phase::unloading)
    ask(request::unload);
  return true;
}

offer_slot* vmbus::find_relid(std::uint32_t relid) noexcept {
  for (offer_slot& slot : offers_)
    if (slot.live && !slot.forgotten && slot.offer.relid == relid)
      return &slot;
  return nullptr;
}

bool vmbus::accept_offer(const channel_offer& offer) noexcept {
  if (find_relid(offer.relid) != nullptr)
    return false;
  const auto found = std::ranges::find(offers_, false, &offer_slot::live);
  offer_slot* const slot = found != offers_.end() ? &*found : offers_.grow();
  if (slot == nullptr) {
    ++offers_dropped_;
    return true;
  }
  *slot = {};
  slot->offer = offer;
  slot->offer.serial = next_serial_++;
  slot->live = true;
  return true;
}

bool vmbus::accept_rescind(std::uint32_t relid) noexcept {
  offer_slot* const slot = find_relid(relid);
  if (slot == nullptr || slot->rescinded)
    return false;
  slot->rescinded = true;
  slot->settled_at = ex_->now() + rescind_linger;
  settle_at_ = std::min(settle_at_, slot->settled_at);
  expect_answer(*slot);
  due_ = true;
  if (slot->channel != nullptr)
    slot->channel->end();
  if (slot->open == opening::abandoned) { // its answer may never come
    slot->open = opening::none;
    slot->close_due = true;
  }
  // What could not be said before is tried once more, as nothing else can be asked about it.
  if (slot->wedged) {
    slot->wedged = false;
    slot->close_due = true;
  }
  for (gpadl_slot& share : gpadls_)
    if (share.state == stage::stuck && share.offer == slot && share.pages_posted == share.pages)
      share.state = stage::closing;
  return true;
}

// Something was posted about a rescinded channel's memory: the host has reply_timeout from now.
void vmbus::expect_answer(offer_slot& slot) noexcept {
  if (!slot.rescinded)
    return;
  slot.give_up_at = ex_->now() + std::max(reply_timeout_, rescind_linger);
  settle_at_ = std::min(settle_at_, slot.give_up_at);
}

bool vmbus::accept_open_result(const host_message& heard) noexcept {
  offer_slot* const slot = find_relid(heard.relid);
  if (slot == nullptr || slot->request.open_id != heard.open_id ||
      (slot->open != opening::sent && slot->open != opening::abandoned))
    return false;
  const bool opened = heard.status == 0;
  if (slot->open == opening::sent) {
    slot->open = opened ? opening::open : opening::refused;
    return true;
  }
  slot->open = opening::none;
  slot->close_due = opened;
  return due_ = true;
}

bool vmbus::accept_created(const host_message& heard) noexcept {
  for (gpadl_slot& share : gpadls_) {
    if (share.state == stage::free || share.id != heard.gpadl)
      continue;
    const bool taken = heard.status == 0;
    // A host may refuse before it has seen all of it.
    if (share.offer == nullptr || share.offer->offer.relid != heard.relid ||
        (share.state != stage::creating &&
         (taken || share.state != stage::posting || share.pages_posted == 0)))
      return false;
    share.state = taken ? stage::created : stage::refused;
    if (!share.owned)
      let_go(share);
    return true;
  }
  return false;
}

bool vmbus::accept_torndown(std::uint32_t id) noexcept {
  for (gpadl_slot& share : gpadls_) {
    if (share.state != stage::tearing || share.id != id)
      continue;
    // One the bus had given up on was rescinded longer ago than rescind_linger.
    if (share.offer != nullptr && share.offer->rescinded && ex_->now() < share.offer->settled_at) {
      share.state = stage::settling;
      return true;
    }
    share.state = stage::returned;
    if (!share.owned)
      free(share);
    return true;
  }
  return false;
}

// Takes back what was torn down and has settled, and has post_offer_work look at the channels
// whose answers are overdue.
bool vmbus::settle() noexcept {
  const time::instant now = ex_->now();
  if (now < settle_at_)
    return false;
  for (gpadl_slot& share : gpadls_) {
    if (share.state != stage::settling || now < share.offer->settled_at)
      continue;
    share.state = stage::returned;
    if (!share.owned)
      free(share);
  }
  watch_rescinded(now);
  due_ = true;
  return true;
}

// Finds when settle() has something to do next.
void vmbus::watch_rescinded(time::instant now) noexcept {
  settle_at_ = time::instant::max();
  for (const offer_slot& slot : offers_)
    if (slot.live && slot.rescinded)
      for (const time::instant at : {slot.settled_at, slot.give_up_at})
        if (at > now)
          settle_at_ = std::min(settle_at_, at);
}

// Whether a rescinded channel can be released: no caller uses it, and what it shares, if
// anything, is what the host said nothing about in time. That stays the host's.
bool vmbus::abandon(offer_slot& slot) noexcept {
  if (slot.shares == 0)
    return true;
  if (ex_->now() < slot.give_up_at)
    return false;
  const auto waited_for = [&slot](const gpadl_slot& share) noexcept {
    return share.state != stage::free && share.offer == &slot &&
           (share.owned || share.state == stage::posting || share.state == stage::closing ||
            share.state == stage::settling);
  };
  if (std::ranges::any_of(gpadls_, waited_for))
    return false;
  for (gpadl_slot& share : gpadls_)
    if (share.state != stage::free && share.offer == &slot)
      share.offer = nullptr;
  slot.shares = 0;
  return true;
}

// --- what the host is told --------------------------------------------------------------

bool vmbus::pump() noexcept {
  if (!due_ || ex_->now() < retry_at_)
    return false;
  for (int i = 0; i < posts_per_poll; ++i) {
    const step made = post_next();
    if (made == step::done)
      continue;
    due_ = made == step::busy;
    return i > 0;
  }
  return true;
}

// Posts one message, the most urgent: a CLOSE goes before the teardown of its rings, that of a
// device's first channel after those of its others, and the release of a channel after
// everything about it.
vmbus::step vmbus::post_next() noexcept {
  if (request_ != request::none)
    return post_request();
  for (offer_slot& slot : offers_)
    if (const step made = post_offer_work(slot); made != step::idle)
      return made;
  if (phase_ == phase::connected)
    for (gpadl_slot& share : gpadls_)
      if (const step made = post_share_work(share); made != step::idle)
        return made;
  return step::idle;
}

vmbus::step vmbus::post_request() noexcept {
  posted outcome = posted::failed;
  if (request_ == request::contact) {
    initiate_contact_message contact{.version = version_, .target_vp = contact_vp_};
    if (version_ >= vmbus_version::v5_0)
      contact.source = vmbus_source;
    outcome = post(bytes_of(contact));
  } else {
    const channel_message_header bare{request_ == request::offers
                                          ? channel_message_type::request_offers
                                          : channel_message_type::unload,
                                      0};
    outcome = post(bytes_of(bare));
  }
  if (outcome == posted::busy)
    return step::busy;
  request_ = request::none;
  if (outcome == posted::failed) {
    request_status_ = post_status_;
    answered_ = true;
  }
  return step::done;
}

vmbus::step vmbus::post_offer_work(offer_slot& slot) noexcept {
  if (!slot.live)
    return step::idle;
  const bool unused = slot.rescinded && slot.channel == nullptr;
  if (slot.forgotten && unused && slot.shares == 0)
    slot.live = false;
  if (slot.forgotten || phase_ != phase::connected)
    return step::idle;
  if (slot.close_due) {
    // A host takes the first channel's CLOSE for the end of the whole device, so it goes last.
    if (slot.offer.subchannel == 0 &&
        std::ranges::any_of(offers_, [&slot](const offer_slot& each) noexcept {
          return each.live && !each.forgotten && each.close_due && each.offer.subchannel != 0 &&
                 each.offer.instance == slot.offer.instance;
        }))
      return step::idle;
    const posted outcome =
        post(bytes_of(relid_message{{channel_message_type::close, 0}, slot.offer.relid}));
    if (outcome == posted::busy)
      return step::busy;
    slot.close_due = false;
    slot.wedged = outcome == posted::failed;
    return step::done;
  }
  if (slot.open == opening::due && !slot.rescinded) {
    const posted outcome = post(bytes_of(slot.request));
    if (outcome == posted::busy)
      return step::busy;
    slot.open = outcome == posted::yes ? opening::sent : opening::refused;
    return step::done;
  }
  if (unused && abandon(slot)) {
    const posted outcome =
        post(bytes_of(relid_message{{channel_message_type::relid_released, 0}, slot.offer.relid}));
    if (outcome == posted::busy)
      return step::busy;
    slot.live = false; // whether or not the host will use the relid again
    watch_rescinded(ex_->now());
    return step::done;
  }
  return step::idle;
}

vmbus::step vmbus::post_share_work(gpadl_slot& share) noexcept {
  if (share.state != stage::posting && share.state != stage::closing)
    return step::idle;
  if (share.state == stage::posting) {
    // Nothing is begun on a rescinded channel; what was begun is finished, to be torn down.
    if (share.offer->rescinded && share.pages_posted == 0)
      return step::idle;
    return post_pages(share);
  }
  // The rings of a channel the host may still open are not to be torn down.
  if (share.offer->open == opening::abandoned)
    return step::idle;
  posted outcome = posted::failed;
  if (!share.offer->wedged)
    outcome = post(
        bytes_of(gpadl_teardown_message{.relid = share.offer->offer.relid, .gpadl = share.id}));
  if (outcome == posted::busy)
    return step::busy;
  share.state = outcome == posted::yes ? stage::tearing : stage::stuck;
  expect_answer(*share.offer);
  return step::done;
}

// The next message of a GPADL's creation.
vmbus::step vmbus::post_pages(gpadl_slot& share) noexcept {
  const std::uint64_t next_page =
      reinterpret_cast<std::uintptr_t>(share.memory.storage()) / shared_page_bytes +
      share.pages_posted;
  const std::uint32_t left = share.pages - share.pages_posted;
  const auto fill = [&](auto* out, std::uint32_t count) noexcept {
    for (std::uint64_t i = 0; i < count; ++i) {
      const std::uint64_t page = next_page + i;
      std::memcpy(reinterpret_cast<std::byte*>(out) + i * sizeof page, &page, sizeof page);
    }
  };
  std::uint32_t count = 0;
  posted outcome = posted::failed;
  if (share.pages_posted == 0) {
    gpadl_header_message header{.relid = share.offer->offer.relid,
                                .gpadl = share.id,
                                .range_bytes = static_cast<std::uint16_t>(8 + 8 * share.pages),
                                .byte_count =
                                    static_cast<std::uint32_t>(share.pages * shared_page_bytes)};
    count = std::min<std::uint32_t>(left, gpadl_header_message::pages_max);
    fill(header.pages, count);
    outcome = post(bytes_of(header).first(offsetof(gpadl_header_message, pages) + 8 * count));
  } else {
    gpadl_body_message body{.number = share.bodies_posted + 1, .gpadl = share.id};
    count = std::min<std::uint32_t>(left, gpadl_body_message::pages_max);
    fill(body.pages, count);
    outcome = post(bytes_of(body).first(offsetof(gpadl_body_message, pages) + 8 * count));
  }
  if (outcome == posted::busy)
    return step::busy;
  if (outcome == posted::failed) {
    // Of a part of it the host will say nothing more, a teardown's answer included.
    share.state = share.pages_posted == 0 ? stage::refused : stage::stuck;
    if (!share.owned)
      let_go(share);
    return step::done;
  }
  share.bodies_posted += share.pages_posted != 0 ? 1 : 0;
  share.pages_posted += count;
  expect_answer(*share.offer);
  if (share.pages_posted == share.pages)
    share.state = stage::creating;
  return step::done;
}

vmbus::posted vmbus::post(std::span<const std::byte> bytes) noexcept {
  post_status_ = detail::post_message_status(port_, connection_, vmbus_message_type, bytes);
  if (post_status_ == 0) {
    busy_posts_ = 0;
    retry_at_ = time::instant::min();
    return posted::yes;
  }
  // Once there is a connection, a host may briefly not know its id.
  const bool passing = post_status_ == detail::status_insufficient_buffers ||
                       (static_cast<error>(post_status_) == error::invalid_connection_id &&
                        phase_ != phase::contacting);
  if (!passing || ++busy_posts_ >= busy_posts_max) {
    busy_posts_ = 0;
    retry_at_ = time::instant::min();
    return posted::failed;
  }
  retry_at_ =
      ex_->now() + time::milliseconds(1 << std::min(busy_posts_ - 1, backoff_doublings_max));
  return posted::busy;
}

} // namespace vtr::hyperv
