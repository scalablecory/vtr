// The host's wish that this machine goes off, or starts again (decision 0265): "Shut Down" in
// Hyper-V Manager, `Stop-VM`, or a management program's InitiateShutdown and InitiateReboot. "Turn
// Off", "Reset" and `Restart-VM` ask nobody: they cut the power.
//
//   const auto wish = co_await hv::shutdown_requested(vm);
//   ... // end the work, leave the bus, and then
//   wish == hv::power_wish::restart ? vtr::platform::reset() : vtr::platform::finish(0);
//
// When the call returns, the host has already been told yes, as Linux tells it before it begins
// to go down. That yes is a promise that the program keeps: it switches the machine off or starts
// it again, also when its last work throws. A program that returns the wish from guest::run keeps
// it so: run() returns the wish even then. A host that waits in vain says at some time that the
// machine does not react. One that was asked for a yes and did not take it, because its ring was
// full or no signal got through, wants the machine off all the same: that is a wish too.
//
// The messages are Microsoft's integration components' and not specified; decision 0265 names the
// sources. The host is untrusted: answer_shutdown checks every length and value.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/coro/task.hpp>
#include <vtr/hyperv/vmbus_message.hpp>
#include <vtr/io/cancel.hpp>

namespace vtr::hyperv {

class guest; // guest.hpp

// The device class of the service's channel.
inline constexpr guid shutdown_class = parse_guid("0e0b6031-5213-4934-818b-38d90ced39db");

// What the host wants.
enum class power_wish : std::uint8_t { off, restart };

// Waits until the host wants the machine off, and has said yes to it when it returns (see above).
// A service that is switched off in the machine's settings, or taken away, is waited for. A wish
// to hibernate is refused, and the wait goes on. The host does not send its wish again, so the
// machine keeps it: each later call returns it at once. It is the `guest` object that does, and a
// second one made in the same boot does not know of it. A program that waited for this and for
// something else, and heard the other first, asks again before it goes on.
// It has four pages of the machine's while it waits, and one of its own.
// Throws: `out_of_space` when there is no memory for it.
task<power_wish> shutdown_requested(guest& vm);
// The same until `stop`, and nothing then, unless a wish was heard before it.
task<std::optional<power_wish>> shutdown_requested(guest& vm, io::cancel_token stop);

// What a message of the host's was.
enum class shutdown_heard : std::uint8_t {
  malformed, // no answer is due
  versions,  // the versions it speaks, and one is agreed
  refused,   // the same, and none is understood: the answer says so
  wish,      // `out_wish`; the answer says yes
  declined,  // a wish that we cannot fulfil, or a message of another kind: the answer says no
};

// Reads one message (a packet's payload), and makes it the guest's answer, in place and of the
// same length. `out_agreed` is whether a version was agreed so far, and is changed by the host's
// word on versions only: no wish is heard before.
shutdown_heard answer_shutdown(std::span<std::byte> message, bool& out_agreed,
                               power_wish& out_wish) noexcept;

} // namespace vtr::hyperv
