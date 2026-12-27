// The host's time, from the time synchronization service that Hyper-V offers on the VMBus:
// asked for once, as a machine asks its real-time clock at boot. Decision 0209 says why once,
// and names the sources; the messages are Microsoft's integration components' and not
// specified.
//
// What comes is what the host believes. No message says how good it is in a way that can be
// relied on (a host that keeps no time of its own says "stratum 0" too), so a reading is worth
// what a real-time clock's is: a time to start from, not a synchronized one.
//
// The host is untrusted: answer_time_sync checks every length and value, and what is malformed
// gets no answer.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/hyperv/vmbus.hpp>
#include <vtr/hyperv/vmbus_channel.hpp>
#include <vtr/hyperv/vmbus_message.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/time/time.hpp>

namespace vtr::hyperv {

class guest; // guest.hpp

// The device class of the service's channel.
inline constexpr guid time_sync_class = parse_guid("9527e630-d0ae-497b-adce-e80ab0175caf");

// A reading: UTC, without leap seconds, at a moment of the partition's reference time.
struct host_time {
  std::int64_t unix_ns = 0; // since 1970, never before it
  time::instant at{};       // of reference_clock (reference_time.hpp)
  // The time at `now`, a later moment of the same clock: the reading, and what has passed.
  [[nodiscard]] std::int64_t unix_ns_at(time::instant now) const noexcept;
};

// The service's message formats that are understood, by the major number they go by.
enum class time_sync_version : std::uint16_t {
  none = 0, // not agreed yet
  v3 = 3,   // Windows Server 2012: the time as of the sending
  v4 = 4,   // Windows Server 2016: the time as of a reference time that is given
};

// What a message of the host's was.
enum class time_sync_heard : std::uint8_t {
  malformed, // or of a kind the service does not have: no answer is due
  versions,  // the versions it speaks; `version` is the one agreed
  refused,   // the same, and none is understood: the answer says so
  time,      // a reading, in `out_time`
  other,     // a message that carries no time to go by
};

// Reads one message (a packet's payload) received at `now`, and makes it the guest's answer, in
// place and of the same length. `version` is what was agreed so far, and is changed by the
// host's word on versions only.
time_sync_heard answer_time_sync(std::span<std::byte> message, time::instant now,
                                 time_sync_version& version, host_time& out_time) noexcept;

// The memory read_host_time shares with the host while it reads: whole pages, page aligned.
inline constexpr std::size_t time_sync_ring_bytes = 4 * std::size_t{shared_page_bytes};

// Opens the service's channel on `offer`, waits for a first reading and closes the channel.
// `executor` runs on reference_clock, and its loop polls `bus` and `interrupts`. `rings` is
// time_sync_ring_bytes long; it is released when the host has let go of it, which may be after
// this has returned. `vp` is this core's vp_index(). Empty if canceled.
// Ask once a boot and keep the reading, whose unix_ns_at() counts on. After it Hyper-V says
// nothing for 5 s, on a new channel or a new connection of the bus too; a deadline before that
// fails. Only a reset of the machine ends it sooner. And a reading given up after the versions
// were agreed can cost the service: Hyper-V may withdraw it.
// Throws: `io_failure` (`host_timeout`) if no reading came until `deadline`,
// (`no_common_version`); what vmbus::open and vmbus_channel's calls throw.
task<std::optional<host_time>> read_host_time(exec::executor& executor, vmbus& bus,
                                              vmbus_interrupts& interrupts, channel_offer offer,
                                              lease rings, std::uint32_t vp, time::instant deadline,
                                              io::cancel_token token = {});

// The same for a program that has its machine (guest.hpp), which waits for 10 s. The machine keeps
// the reading: later calls return it at once, and its unix_ns_at() counts on.
// Throws: `io_failure`: `guest_error::no_clock` where the service is switched off in the
// machine's settings, `clock_silent`, and as above; `out_of_space` without memory to share.
task<host_time> read_host_time(guest& vm);

} // namespace vtr::hyperv
