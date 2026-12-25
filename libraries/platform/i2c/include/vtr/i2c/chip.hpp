// A chip on the bus in one line for each thing it is asked (decision 0243, rules 4 and 6):
//
//   vtr::paged_buffer_pool<> buffers(16);                    // before the bus
//   ... the bus ...
//   auto sensor = i2c::chip_at(bus, buffers, 0x48, 400'000); // an address and a clock
//   const auto bytes = co_await i2c::read_register<2>(*sensor, 0x00);
//
//   chip_at           binds an address, and knows where the bytes on the wire live
//   read_register     sends a register's number and reads what it holds, in one transaction
//   write_register    sends a register's number and what it is to hold, in one transaction
//   when_ready        asks again while the chip refuses its address, up to a limit
//   chip              the concept that the three take: what chip_at gives, or your own
//
// For another shape (a register number of two bytes, a chip that is read without one, more
// parts) there is the device's own `transfer` (i2c.hpp): `sensor->device()`.
//
// The bytes on the wire are in a buffer of the pool: a call takes one, and it goes back when
// the transaction has ended, whatever became of the task that waited. So the pool is declared
// before the bus and outlives it. The register's number is one of the bytes that a buffer has
// to hold. Any pool with `try_acquire()` will do: `paged_buffer_pool` grows, and
// `fixed_buffer_pool` is for a small chip or a simulation.
//
// Nothing here throws, but when_ready is a coroutine and needs a frame.
#pragma once

#include <algorithm>
#include <array>
#include <concepts>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/i2c/i2c.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/time/time.hpp>

namespace vtr::i2c {

// Where the bytes on the wire live: try_acquire() gives a lease whose active region is
// empty, or an empty lease when there is none.
template <class P>
concept buffer_source = requires(P& p) {
  { p.try_acquire() } -> std::same_as<vtr::lease>;
};

// A device and where its transactions get their buffers.
template <class C>
concept chip = requires(C& c) {
  requires device<std::remove_reference_t<decltype(c.device())>>;
  { c.buffer() } -> std::same_as<vtr::lease>;
};

// What chip_at gives: owns the binding of the address, refers to the pool.
template <device Device, buffer_source Buffers>
class attached_chip {
public:
  attached_chip(Device device, Buffers& buffers) noexcept
      : device_(std::move(device)), buffers_(&buffers) {}
  [[nodiscard]] Device& device() noexcept { return device_; }
  [[nodiscard]] vtr::lease buffer() { return buffers_->try_acquire(); }

private:
  Device device_;
  Buffers* buffers_;
};

// The chip at a 7-bit address, on `bus`, which runs at `max_hz` at most when it talks to it.
// `buffers` outlives the bus. Fails as `attach` does: invalid_argument for an address outside
// 0x08 to 0x77, in_use, unsupported.
template <controller Bus, buffer_source Buffers>
[[nodiscard]] result<attached_chip<typename Bus::device_type, Buffers>>
chip_at(Bus& bus, Buffers& buffers, const device_config& config) noexcept {
  auto device = bus.attach(config);
  if (!device)
    return std::unexpected(device.error());
  return attached_chip<typename Bus::device_type, Buffers>(*std::move(device), buffers);
}
template <controller Bus, buffer_source Buffers>
[[nodiscard]] auto chip_at(Bus& bus, Buffers& buffers, std::uint8_t seven_bit_address,
                           std::uint32_t max_hz) noexcept {
  return chip_at(bus, buffers,
                 device_config{.address = address::seven(seven_bit_address), .max_hz = max_hz});
}

namespace detail {

// One transaction that starts with one byte, awaited where it is made. Mirrored in
// `libraries/platform/spi/include/vtr/spi/chip.hpp`: change both.
template <device Device, class Answer>
class [[nodiscard]] register_awaiter {
public:
  register_awaiter(Device& device, vtr::lease buffer, std::byte first,
                   std::span<const std::byte> rest, const message& wire, io::cancel_token stop)
      : no_buffer_(buffer.empty()),
        transfer_(device.transfer(laid_out(std::move(buffer), first, rest, wire), wire, stop)) {}
  register_awaiter(const register_awaiter&) = delete;
  register_awaiter& operator=(const register_awaiter&) = delete;

  bool await_ready() noexcept(noexcept(transfer_.await_ready())) { return transfer_.await_ready(); }
  template <class Promise>
  decltype(auto) await_suspend(std::coroutine_handle<Promise> waiter) noexcept(
      noexcept(transfer_.await_suspend(waiter))) {
    return transfer_.await_suspend(waiter);
  }
  result<Answer> await_resume() noexcept(noexcept(transfer_.await_resume())) {
    const completion done = transfer_.await_resume();
    if (!done.status) {
      const error why = done.status.error();
      return std::unexpected(no_buffer_ && why == error::invalid_argument ? error::no_buffer_space
                                                                          : why);
    }
    if constexpr (std::is_void_v<Answer>) {
      return {};
    } else {
      Answer answer;
      std::ranges::copy(done.buffer.bytes().subspan(1), answer.begin());
      return answer;
    }
  }

private:
  // The buffer as `wire` wants it. One that is missing or too small stays empty, which the
  // controller refuses with nothing sent (`check`), as it refuses any message that does not
  // fit its buffer.
  static vtr::lease laid_out(vtr::lease buffer, std::byte first, std::span<const std::byte> rest,
                             const message& wire) noexcept {
    if (wire.bytes() > buffer.tailroom())
      return buffer;
    buffer.append(1)[0] = first;
    std::ranges::copy(rest, buffer.append(static_cast<std::uint32_t>(wire.bytes() - 1)).begin());
    return buffer;
  }

  bool no_buffer_; // the pool had none; set before the buffer goes to the transfer
  decltype(std::declval<Device&>().transfer(vtr::lease{}, message{}, io::cancel_token{})) transfer_;
};

// What `co_await` gives for what a call returned: an operation, or a task.
template <class Op>
struct awaited {
  using type = std::remove_cvref_t<io::await_result_t<Op>>;
};
template <class Op>
  requires requires(Op op) { std::move(op).operator co_await(); }
struct awaited<Op> : awaited<decltype(std::declval<Op>().operator co_await())> {};

template <class Call>
using answer_of = typename awaited<std::invoke_result_t<Call&>>::type;
template <class Call>
concept asks_a_chip =
    std::invocable<Call&> && std::same_as<typename answer_of<Call>::error_type, error>;

} // namespace detail

// The N bytes of register `reg`: its number is written, and after a repeated START the bytes
// are read, with nothing of another task between. A chip with registers of several bytes says
// in which order it sends them; most begin with the most significant (`vtr::from_be`).
//
// Fails as a transaction does (i2c.hpp), with no_buffer_space also when the pool has no
// buffer, and with invalid_argument when 1 + N bytes do not fit into one: then nothing was
// sent, and another try does not help. With `stop` requested it ends `canceled` when it still
// waits for the bus; a transaction under way may run to its end, which the controller bounds
// (`timeout`). `io::within` puts a limit on it in the same way.
template <std::size_t N, chip Chip>
  requires(N >= 1)
[[nodiscard]] auto read_register(Chip& of, std::uint8_t reg, io::cancel_token stop = {}) {
  using device_type = std::remove_reference_t<decltype(of.device())>;
  return detail::register_awaiter<device_type, std::array<std::byte, N>>(
      of.device(), of.buffer(), std::byte{reg}, {}, message::write_read(1, N), stop);
}

// Writes `bytes` to register `reg` in one transaction. They are copied before this returns.
// Fails as read_register does. `nack_data` means that the chip refused a byte and has taken
// those before it.
template <chip Chip>
[[nodiscard]] auto write_register(Chip& of, std::uint8_t reg, std::span<const std::byte> bytes,
                                  io::cancel_token stop = {}) {
  using device_type = std::remove_reference_t<decltype(of.device())>;
  const bool fits = bytes.size() < UINT32_MAX;
  return detail::register_awaiter<device_type, void>(
      of.device(), fits ? of.buffer() : vtr::lease{}, std::byte{reg}, bytes,
      message::write(static_cast<std::uint32_t>(fits ? bytes.size() + 1 : 0)), stop);
}

// Awaits `ask()`, and again while the chip refuses its address, 1 ms apart: a memory does so
// while it stores what it was given. After `limit` it asks a last time and returns that
// answer, so a chip that is not there is `nack_address`, `limit` later. Any other answer is
// returned at once. `ask` is called for each try and gives an operation or a task:
//
//   co_await i2c::when_ready(time, milliseconds(10),
//                            [&] { return i2c::read_register<4>(memory, 0x20); });
//
// `limit` bounds the asking and not a try. `ask` is kept in the frame, what it refers to
// outlives the task. `stop` ends the pause between two tries; a try that is to end with it
// takes it as well. Throws: out_of_space (no_space) when there is no memory for the frame.
template <io::timer_service Timers, detail::asks_a_chip Call>
task<detail::answer_of<Call>> when_ready(Timers& time, time::duration limit, Call ask,
                                         io::cancel_token stop = {}) {
  const time::instant end = time.now() + limit;
  for (;;) {
    detail::answer_of<Call> answer = co_await ask();
    if (answer || answer.error() != error::nack_address || time.now() >= end)
      co_return answer;
    co_await io::pause_until(time, std::min(time.now() + time::milliseconds(1), end), stop);
    if (stop.requested())
      co_return std::unexpected(error::canceled);
  }
}

} // namespace vtr::i2c
