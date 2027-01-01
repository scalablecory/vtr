// An open VMBus channel, and the interrupts that say something happened on one. A device
// driver sends and receives packets here; `vmbus` (vmbus.hpp) opens and closes channels.
//
// Cores: a channel is owned by the core whose virtual processor it was opened for. That
// core's `vmbus_interrupts` and executor serve it, and everything public here but the
// constructor and destructor runs there. Opening, closing, constructing and destroying are on
// the bus's core, which may be another: the owner attaches the channel once it is open and
// detaches it before it is closed. A signal that comes before the attach is not lost, as
// every wait looks at the ring first.
//
// The non-blocking calls suit a driver with a poll() of its own; the waits, a coroutine.
// Several coroutines may wait on one channel. An interrupt wakes those whose condition holds.
#pragma once

#include <atomic>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/core/intrusive.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/hyperv/detail/condition_wait.hpp>
#include <vtr/hyperv/error.hpp>
#include <vtr/hyperv/hypercall.hpp>
#include <vtr/hyperv/synic.hpp>
#include <vtr/hyperv/vmbus_ring.hpp>
#include <vtr/io/cancel.hpp>

namespace vtr::hyperv {

class vmbus;
class vmbus_interrupts;
struct offer_slot;
struct gpadl_slot;

// A hypercall_port that refers to another, so that the bus is not a template: a hypercall
// costs far more than the indirect call. The port must outlive it.
class port_ref {
public:
  template <hypercall_port Port>
    requires(!std::same_as<Port, port_ref>)
  port_ref(Port& port) noexcept
      : port_(&port), call_([](void* self, std::uint64_t control, std::uint64_t input,
                               std::uint64_t output) noexcept {
          return static_cast<Port*>(self)->call(control, input, output);
        }) {}
  std::uint64_t call(std::uint64_t control, std::uint64_t input, std::uint64_t output) noexcept {
    return call_(port_, control, input, output);
  }

private:
  void* port_;
  std::uint64_t (*call_)(void*, std::uint64_t, std::uint64_t, std::uint64_t) noexcept;
};
static_assert(hypercall_port<port_ref>);

namespace detail {
struct channel_hook : list_hook {};
} // namespace detail

// One channel. Made closed; vmbus::open opens it. Not moved: the bus and the interrupts hold
// its address.
class vmbus_channel : detail::channel_hook {
public:
  // `owner` is the executor of the core that will use the channel.
  explicit vmbus_channel(exec::executor& owner) noexcept : ex_(&owner) {}
  // Closes an open channel without waiting for the host: the ring memory is released once the
  // host has let go of it (vmbus.hpp). No coroutine waits on the channel.
  ~vmbus_channel();
  vmbus_channel(const vmbus_channel&) = delete;
  vmbus_channel& operator=(const vmbus_channel&) = delete;

  // Puts a packet in the ring, and signals the host if it found the ring empty. False if there
  // is no space: see request_space and writable.
  // Throws: `invalid_argument` (`packet_too_long`) if packet_bytes is over packet_max;
  // `state_conflict` (`channel_ended`); `protocol_failure` (`ring_corrupt`); `io_failure` with
  // the hypervisor's status if the host could not be signaled, which a channel about to be
  // rescinded may cause; the packet is in the ring then.
  [[nodiscard]] bool try_send(const outgoing_packet& packet);

  // Copies the next packet into `into`, which the spans of the result refer to. Nothing means
  // the ring is empty and the next packet will interrupt; until then the caller goes on
  // receiving, as interrupts are off. On a channel attached as `channel_user::polls` the next
  // packet may interrupt only after vmbus_interrupts::before_sleep(). Dropped and counted: a
  // packet longer than `into`, and a completion when no packet asked for one.
  // A completion's transaction id is the host's word: look it up (io::op_table's lookup
  // refuses one that is not outstanding), never index with it.
  // Throws: `state_conflict` (`channel_ended`); `protocol_failure` (`ring_corrupt`);
  // `io_failure` as try_send, once there is no packet left to give.
  [[nodiscard]] std::optional<incoming_packet> try_receive(std::span<std::byte> into);

  // Whether a packet of `bytes` (packet_bytes) fits now. If not, the host interrupts when it
  // does, once: ask again after every interrupt. True also if try_send would throw.
  [[nodiscard]] bool request_space(std::size_t bytes) noexcept;

  // Suspend until try_receive has a packet, or a packet of `bytes` fits; `ready` too when the
  // channel ended or its ring is corrupt, which the next call then throws, and readable while a
  // signal is owed, which try_receive repeats: the host may be asleep. A wait for the host's next
  // word has no natural bound, so readable's deadline is the caller's choice.
  [[nodiscard]] auto readable(time::instant deadline = time::instant::max(),
                              io::cancel_token token = {}) noexcept {
    return waits_.until(*ex_, [this]() noexcept { return ended() || has_news(); }, deadline, token);
  }
  [[nodiscard]] auto writable(std::size_t bytes, time::instant deadline,
                              io::cancel_token token = {}) noexcept {
    return waits_.until(
        *ex_, [this, bytes]() noexcept { return request_space(bytes); }, deadline, token);
  }

  // Whether the host has put something in the ring that was not read. For whoever has the channel,
  // or had it last, until it is closed. False promises no interrupt for what comes next: the
  // interrupts of a polled channel stay masked.
  [[nodiscard]] bool unread() noexcept { return in_->readable(); }

  // Whether the hypervisor refused a signal and the host has had none since: it may sleep on what
  // it would find in the rings. try_send and try_receive signal again, and so does signal_again():
  // true when nothing is owed any more. Between two tries the caller lets time pass.
  [[nodiscard]] bool owes_signal() const noexcept { return unsignaled_; }
  [[nodiscard]] bool signal_again() noexcept {
    return !unsignaled_ || ended() || signal_status() == 0;
  }

  // Not open: never opened, closed, or rescinded by the host. Any core.
  [[nodiscard]] bool ended() const noexcept { return ended_.load(std::memory_order_acquire); }
  [[nodiscard]] std::uint32_t relid() const noexcept { return relid_; }
  // The number by which vmbus::holds knows the rings, also after the close; 0 before the first
  // opening.
  [[nodiscard]] std::uint32_t rings_share() const noexcept { return rings_id_; }
  // The longest packet (packet_bytes) the out ring takes.
  [[nodiscard]] std::size_t packet_max() const noexcept { return out_ ? out_->packet_max() : 0; }
  // Packets received and dropped.
  [[nodiscard]] std::uint64_t oversized() const noexcept { return in_ ? in_->oversized() : 0; }
  [[nodiscard]] std::uint64_t stray_completions() const noexcept { return stray_completions_; }

private:
  friend class vmbus;
  friend class vmbus_interrupts;
  friend class intrusive_list<vmbus_channel, detail::channel_hook>;

  void end() noexcept; // the bus's core: nothing more comes
  void interrupted() noexcept;
  bool has_news() noexcept;               // for readable()
  std::uint16_t signal_status() noexcept; // signals the host: the hypervisor's status
  void signal_host();                     // the same, and throws it

  exec::executor* ex_;
  // Set by vmbus::open, and what they point to is the bus's.
  vmbus* bus_ = nullptr;
  offer_slot* offer_ = nullptr;
  gpadl_slot* rings_ = nullptr;
  std::optional<port_ref> port_;
  std::optional<ring_writer> out_;
  std::optional<ring_reader> in_;
  std::uint32_t relid_ = 0, connection_ = 0;
  std::uint32_t rings_id_ = 0; // of the rings' share, kept when the channel is closed
  std::uint64_t requests_ = 0; // completions the host may still send
  std::uint64_t stray_completions_ = 0;
  detail::condition_list waits_;
  bool unsignaled_ = false; // the host is to be signaled, and was not: a signal was refused
  // Written by one core and read by the other, when they are two.
  std::atomic<bool> ended_ = true;
  std::atomic<vmbus_interrupts*> interrupts_ = nullptr; // while attached
  vmbus_channel* next_quiet_ = nullptr;                 // on the list of vmbus_interrupts
};

// How the user of a channel hears of its packets.
enum class channel_user : std::uint8_t {
  waits, // an interrupt tells it of each that finds the ring empty: a coroutine in readable()
  polls, // it calls try_receive() each time the loop goes round, until that gives nothing. After
         // asks_before_sleep() the host interrupts for these only while the core sleeps
};

// One core's channel interrupts: its SynIC's event flags for vmbus_source, one per channel.
// Polled by that core's loop, beside the event source it sleeps on. The caller has enabled
// vmbus_source on `controller` with a vector whose handler makes the loop go round.
class vmbus_interrupts {
public:
  // `controller` outlives the object, and the object every `vmbus` with a channel attached
  // here. `wake(context)` is called on the bus's core to make this core's loop go round, as an
  // inter-processor interrupt does; null where that is this core.
  template <partition_access Access>
  explicit vmbus_interrupts(basic_synic<Access>& controller, void (*wake)(void*) noexcept = nullptr,
                            void* context = nullptr) noexcept
      : controller_(&controller), take_([](void* erased, vmbus_interrupts& self) noexcept {
          static_cast<basic_synic<Access>*>(erased)->take_events(
              vmbus_source, [&self](unsigned flag) noexcept { self.interrupt(flag); });
        }),
        wake_(wake), context_(context) {}
  vmbus_interrupts(const vmbus_interrupts&) = delete;
  vmbus_interrupts& operator=(const vmbus_interrupts&) = delete;

  // Routes an open channel's interrupts to it, and stops doing so. No coroutine waits on a
  // channel being detached. These and before_sleep() run on this core.
  void attach(vmbus_channel& channel, channel_user user = channel_user::waits) noexcept;
  void detach(vmbus_channel& channel) noexcept;

  // Said by the owner of the core's loop, before the first attach (else it panics): whatever puts
  // the core to sleep calls before_sleep() first, right after a turn of the loop whose polls
  // found nothing. Saying it again changes nothing. asking_idle.hpp says and does both.
  void asks_before_sleep() noexcept;
  // Whether the core may sleep: the next packet of a polled channel interrupts from now on. If
  // not, one has come, and the loop goes round again.
  [[nodiscard]] bool before_sleep() noexcept;
  // How often it said no. A loop that counts its sleeps counts these too, and no core slept.
  [[nodiscard]] std::uint64_t kept_awake() const noexcept { return kept_awake_; }

  // Wakes what waits on the channels that were signaled or have ended. For the event loop.
  bool poll() noexcept;

  // Event flags set for a channel that is not attached here. Some are normal: a host signals
  // from the moment a channel opens until it has seen the close.
  [[nodiscard]] std::uint64_t strays() const noexcept { return strays_; }

private:
  friend class vmbus_channel;
  using channel_list = intrusive_list<vmbus_channel, detail::channel_hook>;
  static constexpr std::size_t bucket_count = 32;

  void interrupt(unsigned flag) noexcept;
  void channel_ended() noexcept; // the bus's core

  void* controller_;
  void (*take_)(void*, vmbus_interrupts&) noexcept;
  void (*wake_)(void*) noexcept;
  void* context_;
  channel_list channels_[bucket_count]; // by relid
  vmbus_channel* quiet_ = nullptr;      // the polled ones, as a list, if asks_
  std::uint64_t strays_ = 0, kept_awake_ = 0;
  bool asks_ = false;                    // before_sleep() is called
  bool progress_ = false;                // of the poll under way
  std::atomic<bool> some_ended_ = false; // set by the bus's core, cleared by poll
  std::uint32_t attached_ = 0;           // channels in channels_
};

} // namespace vtr::hyperv
