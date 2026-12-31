// VMBus, the guest's side: agreeing on a version with the host, the channels it offers, the
// memory shared with it, and opening and closing channels. vmbus_channel.hpp is what a device
// driver then uses. Decision 0201 gives the design and decision 0200 the sources.
//
// Everything runs on one core, the bus's: the one whose SynIC takes the host's messages. Its
// event loop polls the bus, and poll() alone talks to the host. The coroutines below only ask
// for something and wait, so one that is canceled or destroyed leaves nothing half done: poll
// finishes or undoes it.
//
// Shared memory (a GPADL) is the host's from the first message about it until the host says it
// has torn it down. No timeout, cancellation or destructor returns it earlier: the bus keeps
// the lease in a gpadl_slot, still trying, and releases it when the host lets go. A host that
// never does keeps the memory, and a bus destroyed then drops such leases without releasing
// them. disconnect() answered is letting go of everything.
//
// A rescind changes little of that: the teardown is posted and its answer waited for. But
// OpenVMM answers it without asking the device, which it closes after the rescind, so an answer
// counts rescind_linger after the rescind at the earliest. A host that answers nothing about a
// rescinded channel keeps the memory for good; its channel id is released all the same after
// reply_timeout, so that the device can be offered again.
//
// The host is untrusted: a message about a channel, a GPADL or a request the bus does not
// have in that very state is counted and changes nothing.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/hyperv/detail/condition_wait.hpp>
#include <vtr/hyperv/detail/slot_table.hpp>
#include <vtr/hyperv/synic.hpp>
#include <vtr/hyperv/vmbus_channel.hpp>
#include <vtr/hyperv/vmbus_message.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/time/time.hpp>

namespace vtr::hyperv {

// How long after a rescind the memory shared with the channel stays unused at least, whatever
// the host answers.
inline constexpr time::duration rescind_linger = time::seconds(1);

// One offer the bus remembers. The members are the bus's.
struct offer_slot {
  // An OPEN: none; to be posted; posted; answered yes; answered no; posted, and whoever
  // asked is gone, so a yes is followed by a CLOSE.
  enum class opening : std::uint8_t { none, due, sent, open, refused, abandoned };

  channel_offer offer;
  open_message request;             // while `open` is due
  vmbus_channel* channel = nullptr; // being opened, or open
  std::uint32_t shares = 0;         // gpadl_slots that name this one
  // Once rescinded: when an answered teardown counts, and when no more answers are waited for.
  time::instant settled_at = time::instant::max(), give_up_at = time::instant::max();
  opening open = opening::none;
  bool live = false;      // holds an offer
  bool rescinded = false; // the slot is freed, and the host told, when nothing uses it
  bool forgotten = false; // rescinded, by a disconnect: the host is told nothing
  bool close_due = false; // a CLOSE is to be posted
  bool wedged = false;    // a CLOSE could not be: the host may still use the rings
};

// One piece of memory shared with the host. The members are the bus's.
struct gpadl_slot {
  // How far the sharing has got, and so whose the memory is.
  enum class stage : std::uint8_t {
    free,
    posting,  // some messages about it are still to be posted; the host's from the first
    creating, // all posted, not answered
    created,
    refused,  // the host did not take it: ours
    closing,  // a teardown is to be posted
    tearing,  // it was, and is not answered
    settling, // torn down after a rescind, rescind_linger not over: its device may be writing
    returned, // torn down: ours
    stuck,    // the host cannot be told: its until a disconnect; a rescind has it tried again
  };

  lease memory;
  lease named = {}; // vmbus::hold's: what packets in these rings named, released together with them
  offer_slot* offer = nullptr; // null once the bus has given up on a rescinded one
  std::uint32_t id = 0;
  std::uint32_t pages = 0, pages_posted = 0;
  std::uint32_t bodies_posted = 0;
  stage state = stage::free;
  bool owned = false; // a caller has it or waits for it; if not, it is torn down and freed
};

// How to reach the host.
struct vmbus_config {
  std::uint32_t vp;                                         // the bus's core: vp_index()
  std::span<const vmbus_version> versions = vmbus_versions; // proposed in this order
  time::duration reply_timeout = time::seconds(10);         // each answer but the next
  time::duration unload_timeout = time::seconds(100);       // a host may flush its disks first
  // Refuses no version at all, and a bound that has passed before the host can answer.
  // connect() panics on what this refuses.
  [[nodiscard]] bool valid() const noexcept {
    return !versions.empty() && reply_timeout.ns > 0 && unload_timeout.ns > 0;
  }
};

// How to open a channel.
struct open_options {
  std::uint32_t vp;           // the channel's core: vp_index() there
  std::size_t out_ring_bytes; // the ring the guest writes, header page included: the first part
                              // of the memory, the rest being the ring it reads
  std::span<const std::byte> user = {}; // at most open_user_bytes, the device class's own
};

// The guest's side of the bus. One per partition.
class vmbus {
public:
  // `hypercalls` and `controller` (this core's SynIC) outlive the object, as do the slots, which
  // are nothing else's: one per offer to remember, and one per GPADL, of which an open channel has
  // one and a network device one more. When they are used up the bus takes more from `more`, a page
  // at a time, on its core and from poll() too; either span may be empty. Without `more` what is
  // given is all there is. The caller has enabled vmbus_source on `controller`, with a vector whose
  // handler makes this core's loop go round.
  template <partition_access Access>
  vmbus(exec::executor& executor, port_ref hypercalls, basic_synic<Access>& controller,
        std::span<offer_slot> offers, std::span<gpadl_slot> gpadls,
        io::op_page_source more = {}) noexcept
      : vmbus(executor, hypercalls, offers, gpadls, more) {
    controller_ = &controller;
    take_ = [](void* erased) noexcept {
      return static_cast<basic_synic<Access>*>(erased)->take(vmbus_source);
    };
  }
  // No channel is open or being opened, and no coroutine waits here. Leases the host still
  // holds are dropped, never released.
  ~vmbus();
  vmbus(const vmbus&) = delete;
  vmbus& operator=(const vmbus&) = delete;
  // Whether a coroutine waits here, or has a channel or is opening one.
  [[nodiscard]] bool waited_for() const noexcept;

  // Agrees on a version and takes the host's offers; returns once it has made them all (more
  // may come later). A bus the firmware left connected starts afresh. Empty if canceled;
  // connected() says whether that was before the version was agreed, or before the last offer.
  // Throws: `io_failure`: `no_vmbus`; `no_common_version`; `contact_refused`; `host_timeout`;
  // `host_unreachable`; or the hypervisor's status. `protocol_failure` (`bad_version_reply`).
  // `state_conflict` (`bus_connected`) when connected, and once a version proposed was not
  // answered, by timeout or cancellation, until a disconnect() is: a late answer could be taken
  // for another's.
  task<std::optional<vmbus_version>> connect(vmbus_config config, io::cancel_token token = {});

  // Has the host forget this guest. Every channel ends, and all memory is the guest's again.
  // False if canceled. Does nothing on a bus that is not connected. Where an earlier call gave up
  // it waits again, as an answer that comes late still counts; and the host is asked again when it
  // could not be told, or was still busy with a contact that it had not answered.
  // Throws: `io_failure` (`host_timeout`, `host_unreachable`, or the hypervisor's status): the
  // memory stays the host's.
  task<bool> disconnect(io::cancel_token token = {});

  // The offers of a device class, in no useful order: number `index` of them, if there is one.
  // A device's first channel only, not its subchannels.
  [[nodiscard]] std::optional<channel_offer> find_offer(const guid& type,
                                                        unsigned index = 0) const noexcept;
  // Whether the host still makes the offer with this serial number.
  [[nodiscard]] bool offered(std::uint32_t serial) const noexcept;
  // As find_offer, waiting for one to come. Empty at the deadline, or if canceled.
  task<std::optional<channel_offer>> wait_offer(guid type, unsigned index, time::instant deadline,
                                                io::cancel_token token = {});

  // Opens `channel` on `offer`, with `rings` (its whole storage, page aligned) as the two
  // rings. False if canceled. Whatever goes wrong, `rings` is released when the host has let
  // go of it.
  // Throws: `invalid_argument` (`bad_shared_memory`) if either ring is not whole pages, two or
  // more; `state_conflict` (`offer_gone`; `bus_not_connected`; `channel_in_use`, also where
  // the CLOSE of an earlier channel could not be posted);
  // `out_of_space` (`too_many_shares`); `io_failure` (`share_refused`, `open_refused`,
  // `host_timeout`, `host_unreachable`).
  task<bool> open(vmbus_channel& channel, channel_offer offer, lease rings, open_options options,
                  io::cancel_token token = {});

  // Closes a channel, rescinded or not, and returns its rings' memory. The caller has detached
  // it from its interrupts. An offer not rescinded can be opened again at once. After a rescind
  // the memory comes rescind_linger later at the earliest.
  // Empty if canceled, or if the channel was not open: canceled memory is released later.
  // Throws: `io_failure` (`host_timeout`, `host_unreachable`): the channel is closed, and the
  // memory released when the host lets go of it. `out_of_space` from the call itself, without
  // memory for its one frame: nothing has begun then. The same for unshare().
  task<lease> close(vmbus_channel& channel, io::cancel_token token = {});

  // Shares `memory` (its whole storage, page aligned) with the device behind `offer`, and
  // returns the id by which the device's own messages name it. Empty if canceled. Failures
  // release `memory`, and throw, as open's do.
  task<std::optional<std::uint32_t>> share(channel_offer offer, lease memory,
                                           io::cancel_token token = {});
  // Takes it back: as close(). `id` is one share() returned.
  task<lease> unshare(std::uint32_t id, io::cancel_token token = {});
  // Gives it up without waiting, for a destructor: the memory is released once the host lets
  // go of it.
  void release(std::uint32_t id) noexcept;
  // Keeps memory that packets in `channel`'s ring named to the host, for a driver that is done with
  // it when the host may not be: it is released together with the channel's rings, at once if the
  // host has let go of those. For a channel that was open, closed since or not, and one piece for
  // each time that it was: it panics at a second.
  void hold(const vmbus_channel& channel, lease memory) noexcept;

  // --- a device's further channels (vmbus_further.cpp) ---
  // Only a driver with several channels calls these, and only its program links them.

  // The newest offer of channel `number`, 1 or more, of the device `instance`, among those that
  // came with the serial number `since` or a later one.
  [[nodiscard]] std::optional<channel_offer>
  find_further(const guid& instance, std::uint16_t number, std::uint32_t since) const noexcept;
  // The serial number that the next offer will have.
  [[nodiscard]] std::uint32_t next_serial() const noexcept { return next_serial_; }
  // Closes a channel without waiting, open or not: its rings are released once the host has let go
  // of them. The caller has detached it from its interrupts.
  void give_up(vmbus_channel& channel) noexcept;
  // Tells the host at once to close each further channel of the device that is given up. A host
  // takes the first channel's CLOSE for the end of the whole device, so a driver that cannot wait
  // calls this before it gives up that one. False if the host has no room for a message now: poll()
  // then posts them in any order.
  bool post_further_closes(const guid& instance) noexcept;
  // Whether the host may still use the shared memory with this number (vmbus_channel's
  // rings_share, or share()'s).
  [[nodiscard]] bool holds(std::uint32_t share) const noexcept;

  // Takes the host's messages and posts what is due. For the event loop.
  bool poll() noexcept;
  // When poll() has work that no message from the host announces: a message the host had no room
  // for is due again, or a rescinded channel's memory or id is.
  [[nodiscard]] time::instant next_deadline() const noexcept;

  [[nodiscard]] bool connected() const noexcept { return phase_ == phase::connected; }
  [[nodiscard]] vmbus_version version() const noexcept { return version_; }
  // Host messages that were malformed or about nothing the bus knows, and offers there was no
  // slot for and no memory for more: dropped. The host makes an offer once, so the device behind
  // one that is dropped is not seen until the next connection.
  [[nodiscard]] std::uint64_t unexpected() const noexcept { return unexpected_; }
  [[nodiscard]] std::uint64_t offers_dropped() const noexcept { return offers_dropped_; }
  // Pages the host still holds that no caller has any use for: until it answers their teardown.
  [[nodiscard]] std::size_t withheld_pages() const noexcept;

private:
  friend class vmbus_channel;
  using stage = gpadl_slot::stage;
  using opening = offer_slot::opening;
  // lost: the host did not answer a contact, or could not be told of an unload, so what it thinks
  // is unknown. Only an unload that it answers ends that.
  enum class phase : std::uint8_t { idle, contacting, connected, unloading, lost };
  // What the bus itself has to post next.
  enum class request : std::uint8_t { none, contact, offers, unload };
  enum class posted : std::uint8_t { yes, busy, failed };
  // What one step of pump() came to.
  enum class step : std::uint8_t { idle, busy, done };
  class share_guard;
  class open_guard;

  vmbus(exec::executor& executor, port_ref hypercalls, std::span<offer_slot> offers,
        std::span<gpadl_slot> gpadls, io::op_page_source more) noexcept;

  // vmbus.cpp: what callers ask.
  void ask(request what) noexcept;
  bool contacted(wait_outcome outcome);
  task<bool> created(gpadl_slot& share, io::cancel_token token);
  task<lease> take_back(vmbus_channel* channel, gpadl_slot* of, io::cancel_token token);
  offer_slot& live_offer(const channel_offer& offer);
  gpadl_slot& begin_share(offer_slot& offer, lease memory);
  gpadl_slot& owned_share(std::uint32_t id) noexcept;
  void separate(vmbus_channel& channel) noexcept;
  void let_go(gpadl_slot& share) noexcept;
  void free(gpadl_slot& share) noexcept;
  void take_everything_back() noexcept;
  auto until(auto condition, time::duration timeout, io::cancel_token token) noexcept;

  // vmbus_poll.cpp: what is said to the host and heard from it.
  void handle(const message& received) noexcept;
  bool accept(const host_message& heard) noexcept;
  bool accept_late_version(const host_message& heard) noexcept;
  bool accept_offer(const channel_offer& offer) noexcept;
  bool accept_rescind(std::uint32_t relid) noexcept;
  bool accept_open_result(const host_message& heard) noexcept;
  bool accept_created(const host_message& heard) noexcept;
  bool accept_torndown(std::uint32_t id) noexcept;
  bool settle() noexcept;
  void watch_rescinded(time::instant now) noexcept;
  bool abandon(offer_slot& slot) noexcept;
  void expect_answer(offer_slot& slot) noexcept;
  bool pump() noexcept;
  step post_next() noexcept;
  step post_request() noexcept;
  step post_offer_work(offer_slot& slot) noexcept;
  step post_share_work(gpadl_slot& share) noexcept;
  step post_pages(gpadl_slot& share) noexcept;
  posted post(std::span<const std::byte> bytes) noexcept;
  offer_slot* find_relid(std::uint32_t relid) noexcept;

  exec::executor* ex_;
  port_ref port_;
  void* controller_ = nullptr;
  std::optional<message> (*take_)(void*) noexcept = nullptr;
  detail::slot_table<offer_slot> offers_;
  detail::slot_table<gpadl_slot> gpadls_;
  detail::condition_list waits_;

  phase phase_ = phase::idle;
  request request_ = request::none;
  bool due_ = false; // something may be waiting to be posted
  // The answer to request_, or to the last one posted; reset when a request is made.
  bool answered_ = false;
  bool contact_owed_ = false;        // the host has not answered the last contact, and nobody waits
  std::uint16_t request_status_ = 0; // the hypercall's, if it could not be posted at all
  std::uint16_t post_status_ = 0;    // of the last message posted, or not
  std::optional<host_message> reply_; // to a contact

  vmbus_version version_{};
  std::uint32_t contact_vp_ = 0;
  std::uint32_t connection_ = vmbus_connection; // where messages are posted
  time::duration reply_timeout_ = time::seconds(10);
  time::duration unload_timeout_ = time::seconds(100);

  unsigned busy_posts_ = 0;                        // in a row
  time::instant retry_at_ = time::instant::min();  // not before
  time::instant settle_at_ = time::instant::max(); // the slots' next settled_at or give_up_at
  std::uint32_t next_id_ = 1;                      // for GPADLs and OPENs
  std::uint32_t next_serial_ = 1;
  std::uint64_t unexpected_ = 0, offers_dropped_ = 0;
};

} // namespace vtr::hyperv
