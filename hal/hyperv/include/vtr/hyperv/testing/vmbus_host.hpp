// A simulated VMBus host, for host tests of the bus and of the devices on it: a
// hypercall_port on one side, the SynIC pages of hypervisor_model.hpp on the other, in
// virtual time (`virtual_loop`).
//
// Models (the sources are in decision 0200): connection ids and version negotiation from 4.0
// to 6.0, the 5.0 change of connection included; offers, rescinds and releases (a relid is
// used again, and a withdrawn device offered again, once the guest has released it); GPADLs in
// several messages; opening and closing; unload, and a contact on a bus in use; both rings of
// an open channel, read and written through the GPADL's page list, with the signals each
// side owes the other. A device is a `host_device`: what it does with a packet is a function.
// What a guest must not do is recorded in `violations`, among it releasing memory the host
// still has (guest_memory reports that) and lending such memory again. The host has it until
// it no longer uses it and has told the guest so: it answered the teardown, refused the GPADL,
// or answered an unload or a contact. A rescind alone tells the guest nothing.
// Faults: a message type left unanswered, of every channel or of one device's, answered twice or
// answered late; no buffers for a number of posts; refusals; and `say`, which sends the guest any
// bytes. A withdrawn channel's requests are answered as OpenVMM does or not at all
// (`answers_rescinded`), and its device stops using the shared memory at the rescind or, as
// OpenVMM's, later (`closes_after`). An unload that comes before a late answer to the contact is
// not heard, as by OpenVMM.
// Assumes: a contact that is left unanswered (`mute`) has connected the guest all the same; and
// an unload ends every device at once, also one that was withdrawn and would still write
// (`closes_after`), so that its answer leaves no late write behind; what the host had answered the
// teardown of by then is the guest's from the unload on.
// A device's further channels are `host_device`s of the same instance, which its model offers when
// the guest asks it for them (netvsp_model.hpp): the bus knows no request for channels.
// Does not model: monitor pages, moving a channel to another processor, protocol 6.0's optional
// features, the throttling of a guest that signals too much.
#pragma once

#include "hypervisor_model.hpp"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/hyperv/vmbus_message.hpp>
#include <vtr/hyperv/vmbus_ring.hpp>
#include <vtr/time/time.hpp>

namespace vtr::hyperv::testing {

// Virtual time: a clock, and the event source a loop sleeps on. Sleeping moves the clock to
// the next event or the deadline. Sleeping with neither is a guest that waits for good: it
// panics.
// In a simulation with a clock of its own the loop starts at that clock's time and is told of
// it with follow(), and the simulation sleeps no longer than next_event().
class virtual_loop {
public:
  explicit virtual_loop(vtr::time::instant start = vtr::time::instant{1'000'000'000}) noexcept
      : now_(start) {}
  [[nodiscard]] vtr::time::instant now() const noexcept { return now_; }
  void follow(vtr::time::instant now) noexcept { now_ = std::max(now_, now); }
  // When poll() has something to do; instant::max() for never.
  [[nodiscard]] vtr::time::instant next_event() const noexcept {
    return events_.empty() ? vtr::time::instant::max() : events_.begin()->first;
  }
  void after(vtr::time::duration delay, std::function<void()> event) {
    events_.emplace(now_ + delay, std::move(event));
  }
  bool poll();
  void wait(vtr::time::instant deadline) {
    ++sleeps;
    const auto next = std::min(deadline, next_event());
    if (next == vtr::time::instant::max())
      vtr::panic("virtual_loop: nothing will ever happen");
    follow(next);
  }
  std::uint64_t sleeps = 0;

private:
  vtr::time::instant now_;
  std::multimap<vtr::time::instant, std::function<void()>> events_;
};

class vmbus_host;
struct host_channel;

// A packet as the host reads it from a guest's ring.
struct host_packet {
  std::uint16_t type = 0, flags = 0;
  std::uint64_t transaction = 0;
  std::vector<std::byte> descriptor = {}, payload = {};
};

// A device the host offers.
struct host_device {
  guid type, instance;
  std::function<void(vmbus_host&, host_channel&, const host_packet&)> on_packet;
  // on_space: the guest made the room a refused send waits for.
  std::function<void(vmbus_host&, host_channel&)> on_open, on_close, on_space;
  bool refuse_open = false;
  // The guest's messages about this channel alone that are never answered, as vmbus_host::mute:
  // an OPEN, a GPADL, its teardown.
  std::set<channel_message_type> mute = {};
  std::uint16_t subchannel = 0; // which channel of its instance; 0 is the first
};

// Memory the guest shares, as far as its messages have named the pages.
struct host_gpadl {
  std::uint32_t relid = 0, id = 0;
  std::size_t expected = 0; // pages
  std::vector<std::byte*> pages = {};
  std::uint32_t bodies = 0;
  std::uint64_t loan = 0;  // which one it is, of all the guest ever sent
  bool lent_twice = false; // a page of it was lent already: reported
  bool torn_down = false;  // the guest was told so, while a withdrawn device still uses it
  [[nodiscard]] bool complete() const { return pages.size() == expected; }
};

// A channel offered and not released yet, open or not, as the host knows it.
struct host_channel {
  host_device* device = nullptr;
  std::uint32_t relid = 0, connection = 0;
  std::uint64_t serial = 0; // of the offer: tells apart channels of one relid
  bool open = false, revoked = false;
  bool gone = false;   // revoked, and the device has let go of the memory
  bool paused = false; // the device reads nothing until vmbus_host::resume
  std::uint32_t gpadl = 0, in_page = 0;
  std::uint32_t last_open = 0; // the OPEN answered last, by the guest's number for it
  std::vector<std::byte> user;
  std::uint32_t target_vp = 0;
  std::uint32_t guest_read = 0, host_write = 0; // the host's own indices
  std::uint64_t signals = 0;                    // from the guest
  std::uint64_t idle_signals = 0;               // of them, that found nothing new
  std::uint64_t interrupts = 0;                 // to the guest
  std::uint64_t wanted_space = 0;               // the host waits to write this much
};

// The host. The hypervisor, the loop and the devices it offers must outlive it.
class vmbus_host {
public:
  vmbus_host(hypervisor& hv, virtual_loop& loop) : hv_(&hv), loop_(&loop) {}
  [[nodiscard]] hypervisor& hyper() const noexcept { return *hv_; }
  [[nodiscard]] virtual_loop& clock() const noexcept { return *loop_; }

  // --- what a test sets ----------------------------------------------------------------
  std::set<std::uint32_t> versions = {0x40000, 0x40001, 0x50000, 0x50001,
                                      0x50002, 0x50003, 0x60000};
  bool has_contact_connection = true;      // false as hosts before 5.0: connection 4 is unknown
  std::uint32_t message_connection = 0x51; // what 5.0 and later are told to use
  std::uint8_t contact_state = 0;
  bool absent = false;                          // no VMBus: every connection is unknown
  int busy_posts = 0;                           // this many more posts find no buffer
  std::uint64_t busy_after = ~std::uint64_t{0}; // and so does every one after this many
  int unknown_connection_posts = 0;             // this many more find no connection
  std::uint16_t post_failure = 0;               // the status of posts of `failing`
  std::set<channel_message_type> failing;
  std::set<channel_message_type> mute, twice; // by the type of the guest's message
  std::map<channel_message_type, vtr::time::duration> late;
  vtr::time::duration delay = vtr::time::microseconds(10); // of every answer
  int refuse_gpadls = 0;
  int refuse_signals = 0;        // the next so many, by the hypervisor: nobody hears them
  bool answers_rescinded = true; // teardowns and GPADLs of a withdrawn channel
  // From a rescind until the device lets go of the memory. When it does it writes to the ring
  // the guest reads, every byte of its data: a last packet, for all the guest knows.
  vtr::time::duration closes_after{0};
  // Whose SynIC gets the interrupts of a channel opened for that processor. One that is not here
  // has the hypervisor's own.
  std::map<std::uint32_t, hypervisor*> processors;
  // Asked first for each hypercall. True: it is one of a processor on another thread than the
  // host's, and the test makes it again on the host's own.
  std::function<bool(std::uint64_t control, std::uint64_t input)> take_call;

  // --- what a test reads ---------------------------------------------------------------
  std::vector<std::string> violations;
  std::vector<channel_message_type> heard;
  std::uint32_t version = 0; // agreed; 0: not connected
  std::uint32_t contact_vp = 0;
  std::uint64_t posts = 0; // every attempt, refused ones included
  int late_writes = 0;     // to the rings of a withdrawn channel

  [[nodiscard]] std::size_t count(channel_message_type type) const {
    return static_cast<std::size_t>(std::ranges::count(heard, type));
  }
  [[nodiscard]] bool holds(const std::byte* memory, std::size_t bytes) const {
    const auto lent = lent_.lower_bound(memory);
    return lent != lent_.end() && std::less<>{}(lent->first, memory + bytes);
  }
  [[nodiscard]] std::size_t gpadls() const { return gpadls_.size(); }
  // Byte `at` of memory the guest shared, or null; what follows it does up to the page's end.
  [[nodiscard]] std::byte* shared(std::uint32_t gpadl, std::size_t at) const {
    const auto found = gpadls_.find(gpadl);
    if (found == gpadls_.end() || !found->second.complete() ||
        at / 4096 >= found->second.pages.size())
      return nullptr;
    return found->second.pages[at / 4096] + at % 4096;
  }
  [[nodiscard]] std::size_t shared_bytes(std::uint32_t gpadl) const {
    const auto found = gpadls_.find(gpadl);
    return found == gpadls_.end() ? 0 : found->second.pages.size() * 4096;
  }
  host_channel* channel_of(const host_device& device) {
    for (auto& [relid, channel] : channels_)
      if (channel.device == &device)
        return &channel;
    return nullptr;
  }

  // --- the host's own actions ----------------------------------------------------------
  void add(host_device& device) {
    devices_.push_back(&device);
    if (version != 0 && offered_)
      offer(device);
  }
  // Withdraws a device's channel, now.
  void rescind(host_device& device);
  // Any channel message, from raw bytes.
  void say(std::span<const std::byte> payload) {
    hv_->post(vtr::hyperv::vmbus_source, vtr::hyperv::vmbus_message_type, payload);
  }
  void say_numbers(channel_message_type type, std::vector<std::uint32_t> numbers) {
    std::vector<std::uint32_t> words = {static_cast<std::uint32_t>(type), 0};
    words.insert(words.end(), numbers.begin(), numbers.end());
    say(std::as_bytes(std::span(words)));
  }

  // The hypercall_port.
  std::uint64_t call(std::uint64_t control, std::uint64_t input, std::uint64_t) noexcept;

  // --- rings, the host's end -----------------------------------------------------------

  // Writes a packet to the guest. False if it does not fit: the host then waits for space.
  bool send(host_channel& channel, std::uint16_t type, std::uint16_t flags,
            std::uint64_t transaction, std::span<const std::byte> descriptor,
            std::span<const std::byte> payload);
  // The same from the bytes of a packet without its trailer.
  bool send_raw(host_channel& channel, std::span<const std::byte> packet);
  // Reads the next packet the guest wrote.
  std::optional<host_packet> receive(host_channel& channel);
  void interrupt(host_channel& channel) {
    ++channel.interrupts;
    const auto own = processors.find(channel.target_vp);
    hypervisor& target = own == processors.end() ? *hv_ : *own->second;
    target.set_event(vtr::hyperv::vmbus_source, channel.relid);
  }
  // Lets a paused device read what has come.
  void resume(host_channel& channel) {
    channel.paused = false;
    serve(channel);
  }
  // A field of a ring's header: 0 write index, 1 read index, 2 interrupt mask, 3 space wanted,
  // 16 features. `to_guest` is the ring the host writes. Atomic, as a guest on another thread
  // reads and writes them at the same time, and in one order: either side writes its index and
  // then looks whether the other one sleeps.
  std::uint32_t index(host_channel& channel, bool to_guest, std::size_t field) {
    return __atomic_load_n(header(channel, to_guest) + field, __ATOMIC_SEQ_CST);
  }
  void set_index(host_channel& channel, bool to_guest, std::size_t field, std::uint32_t value) {
    __atomic_store_n(header(channel, to_guest) + field, value, __ATOMIC_SEQ_CST);
  }
  std::size_t ring_bytes(host_channel& channel, bool to_guest) {
    const std::size_t pages = gpadls_.at(channel.gpadl).pages.size();
    return 4096 * (to_guest ? pages - channel.in_page - 1 : channel.in_page - 1);
  }

private:
  std::uint32_t* header(host_channel& channel, bool to_guest) {
    return reinterpret_cast<std::uint32_t*>(
        gpadls_.at(channel.gpadl).pages[to_guest ? channel.in_page : 0]);
  }
  std::byte* ring_byte(host_channel& channel, bool to_guest, std::uint32_t at) {
    const std::size_t page = (to_guest ? channel.in_page : 0) + 1 + at / 4096;
    return gpadls_.at(channel.gpadl).pages[page] + at % 4096;
  }

  // A withdrawn channel's device is done with everything the guest shared.
  void let_go(host_channel& channel);
  // Whether the guest may be told no more about this channel.
  bool silent(std::uint32_t relid) const {
    const auto found = channels_.find(relid);
    return !answers_rescinded && (found == channels_.end() || found->second.revoked);
  }

  void offer(host_device& device);

  // Answers the guest's message of type `asked`, about channel `relid` or none, as the faults set
  // for it say.
  void answer(channel_message_type asked, std::function<void()> what, std::uint32_t relid = 0) {
    const auto about = channels_.find(relid);
    if (mute.contains(asked) ||
        (about != channels_.end() && about->second.device->mute.contains(asked)))
      return;
    const auto extra = late.find(asked);
    const auto when = extra == late.end() ? delay : extra->second;
    if (twice.contains(asked))
      loop_->after(when, what);
    loop_->after(when, std::move(what));
  }

  std::uint64_t post(std::uint32_t connection, std::uint32_t message_type,
                     std::span<const std::byte> payload);

  static std::uint32_t word(std::span<const std::byte> payload, std::size_t at) {
    std::uint32_t value = 0;
    if (at + 4 <= payload.size())
      std::memcpy(&value, payload.data() + at, 4);
    return value;
  }

  void contact(std::uint32_t connection, std::span<const std::byte> payload);

  // As if the guest had never been: a contact or an unload.
  void forget();

  void take(channel_message_type kind, std::span<const std::byte> payload);

  host_channel* known(std::uint32_t relid, const char* what) {
    const auto found = channels_.find(relid);
    if (found != channels_.end())
      return &found->second;
    violations.push_back(std::string(what) + " of an unknown channel");
    return nullptr;
  }

  // Notes a page as lent by `gpadl`, and reports one that the guest had not got back.
  void lend(host_gpadl& gpadl, std::byte* page);
  // The guest is being told that the memory of loan `loan`, or of every one up to it, is its own.
  void give_back(std::uint64_t loan) {
    std::erase_if(lent_, [loan](const auto& each) { return each.second.loan == loan; });
  }
  void give_back_to(std::uint64_t loan) {
    std::erase_if(lent_, [loan](const auto& each) { return each.second.loan <= loan; });
  }
  void add_pages(host_gpadl& gpadl, std::span<const std::byte> numbers);
  void gpadl_header(std::span<const std::byte> payload);
  void gpadl_body(std::span<const std::byte> payload);
  void teardown(std::uint32_t relid, std::uint32_t id);

  void open(std::span<const std::byte> payload);
  void close(host_channel& channel) {
    if (!channel.open)
      violations.emplace_back("a close of a closed channel");
    if (channel.open && channel.device->on_close)
      channel.device->on_close(*this, channel);
    channel.open = false;
  }

  std::uint64_t signal(std::uint32_t connection, std::uint32_t flag);
  void serve(host_channel& channel) {
    while (channel.open && !channel.paused) {
      const auto packet = receive(channel);
      if (!packet)
        return;
      if (channel.device->on_packet)
        channel.device->on_packet(*this, channel, *packet);
    }
  }

  hypervisor* hv_;
  virtual_loop* loop_;
  std::vector<host_device*> devices_;
  std::map<std::uint32_t, host_channel> channels_;
  std::map<std::uint32_t, host_gpadl> gpadls_;
  // The pages the guest may not touch: those of gpadls_, which the host uses, and those of
  // which it has not told the guest that it no longer does.
  struct lent_page {
    std::uint32_t gpadl = 0;
    std::uint64_t loan = 0;
  };
  std::map<const std::byte*, lent_page> lent_;
  std::uint64_t loans_ = 0;
  std::set<std::uint32_t> dropped_gpadls_; // let go of at a rescind, without a teardown
  std::vector<host_device*> waiting_;      // to be offered when their last channel is released
  std::uint64_t offers_made_ = 0;
  bool offered_ = false;
  std::uint32_t connecting_ = 0; // the version of a contact whose answer is still to come
  bool contact_answered_ = true; // or there was none
};
static_assert(vtr::hyperv::hypercall_port<vmbus_host>);

// Page-aligned memory for a guest to share, as leases. Releasing one the host still has is a
// violation, and the storage itself is freed only with this object. So is releasing memory that
// another core still looks at, or a frame on another core than its pool's: a test that turns
// several cores one after another says which, and the guest under test is asked nothing.
class guest_memory {
public:
  explicit guest_memory(vmbus_host& host) : host_(&host) {}
  vtr::lease take(std::size_t pages) { return take_block(pages, std::nullopt); }
  // From the pool of core `of`, on which alone it may be released.
  vtr::lease take_of(std::uint32_t of, std::size_t pages) { return take_block(pages, of); }
  int out = 0;            // leases not released
  std::uint32_t core = 0; // the core that runs now
  // Whether a device still reads memory that no GPADL names, as what a packet points to. It may
  // not be released either.
  std::function<bool(std::span<const std::byte>)> read_by_device = {};
  // Core `by` may look at this memory until done(by).
  void in_use(std::uint32_t by, std::span<const std::byte> memory) {
    used_.emplace_back(by, memory);
  }
  void done(std::uint32_t by) {
    std::erase_if(used_, [by](const auto& each) { return each.first == by; });
  }

private:
  struct block_type {
    guest_memory* owner;
    std::vector<page> pages;
    std::optional<std::uint32_t> pool;
  };
  vtr::lease take_block(std::size_t pages, std::optional<std::uint32_t> pool);
  void released(const block_type& block);
  std::vector<std::pair<std::uint32_t, std::span<const std::byte>>> used_;
  vmbus_host* host_;
  std::deque<block_type> blocks_; // the leases point at them, so they stay where they are
};

} // namespace vtr::hyperv::testing

#include <vtr/hyperv/testing/detail/vmbus_host_impl.hpp> // IWYU pragma: export
