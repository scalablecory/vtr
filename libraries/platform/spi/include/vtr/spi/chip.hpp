// A chip on the bus in one line for each thing it is asked (decision 0243, rules 4 and 7):
//
//   vtr::paged_buffer_pool<> buffers(16);  // before the bus
//   ... the bus ...
//   auto flash = spi::chip_at(bus, buffers, {.chip_select = 0, .max_hz = 10'000'000});
//   const auto id = co_await spi::command<3>(*flash, 0x9f);
//
//   chip_at    binds a chip select, and knows where the bytes on the wire live
//   command    sends a command, and reads its answer or sends its data, in one transaction
//   silent     whether bytes look like those of a chip that is not there
//   chip       the concept that command takes: what chip_at gives, or your own
//
// For another shape (an answer that comes while the command goes out, a command of several
// bytes, words of more than 8 bits) there is the device's own `transfer` (spi.hpp):
// `flash->device()`.
//
// The bytes on the wire are in a buffer of the pool: a call takes one, and it goes back when
// the transaction has ended, whatever became of the task that waited. So the pool is declared
// before the bus and outlives it. The command is one of the bytes that a buffer has to hold.
// Any pool with `try_acquire()` will do: `paged_buffer_pool` grows, and `fixed_buffer_pool` is
// for a small chip or a simulation.
//
// Nothing here throws, and nothing is a coroutine.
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
#include <vtr/io/cancel.hpp>
#include <vtr/spi/spi.hpp>

namespace vtr::spi {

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

// What chip_at gives: owns the binding of the chip select, refers to the pool.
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

// The chip that `config` describes, on `bus`. `buffers` outlives the bus. Fails as `attach`
// does: invalid_argument for a chip select that is not there or without max_hz, in_use,
// unsupported.
template <controller Bus, buffer_source Buffers>
[[nodiscard]] result<attached_chip<typename Bus::device_type, Buffers>>
chip_at(Bus& bus, Buffers& buffers, const device_config& config) noexcept {
  auto device = bus.attach(config);
  if (!device)
    return std::unexpected(device.error());
  return attached_chip<typename Bus::device_type, Buffers>(*std::move(device), buffers);
}

namespace detail {

// One transaction that starts with one byte, awaited where it is made. Mirrored in
// `libraries/platform/i2c/include/vtr/i2c/chip.hpp`: change both.
template <device Device, class Answer>
class [[nodiscard]] command_awaiter {
public:
  command_awaiter(Device& device, vtr::lease buffer, std::byte first,
                  std::span<const std::byte> rest, const message& wire, io::cancel_token stop)
      : no_buffer_(buffer.empty()),
        transfer_(device.transfer(laid_out(std::move(buffer), first, rest, wire), wire, stop)) {}
  command_awaiter(const command_awaiter&) = delete;
  command_awaiter& operator=(const command_awaiter&) = delete;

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

} // namespace detail

// Sends the command `first`, then `data`, under one chip select. The bytes are copied before
// this returns.
//
// Fails as a transaction does (spi.hpp), with no_buffer_space also when the pool has no
// buffer, and with invalid_argument when 1 + data.size() bytes do not fit into one: then
// nothing was sent, and another try does not help. A device with words of more than 8 bits is
// invalid_argument as well. With `stop` requested it ends `canceled`; bytes may have gone out
// by then. `io::within` puts a limit on it in the same way.
//
// Success means that the bytes went out, not that a chip took them: SPI has no answer for
// that.
template <chip Chip>
[[nodiscard]] auto command(Chip& of, std::uint8_t first, std::span<const std::byte> data,
                           io::cancel_token stop = {}) {
  using device_type = std::remove_reference_t<decltype(of.device())>;
  const bool fits = data.size() < UINT32_MAX;
  return detail::command_awaiter<device_type, void>(
      of.device(), fits ? of.buffer() : vtr::lease{}, std::byte{first}, data,
      message::write(static_cast<std::uint32_t>(fits ? data.size() + 1 : 0)), stop);
}

// Sends the command `first` and reads N bytes of answer, under one chip select; what comes in
// while the command goes out is dropped. With no N it sends the command alone. It fails as the
// call above does.
//
// Success means that N bytes came in, not that a chip sent them: `silent` below. A chip with
// answers of several bytes says in which order it sends them; most begin with the most
// significant (`vtr::from_be`).
template <std::size_t N = 0, chip Chip>
[[nodiscard]] auto command(Chip& of, std::uint8_t first, io::cancel_token stop = {}) {
  if constexpr (N == 0) {
    return command(of, first, std::span<const std::byte>{}, stop);
  } else {
    using device_type = std::remove_reference_t<decltype(of.device())>;
    return detail::command_awaiter<device_type, std::array<std::byte, N>>(
        of.device(), of.buffer(), std::byte{first}, {}, message::write_read(1, N), stop);
  }
}

// Whether the bytes are all ones or all zeros, which is what a line gives that no chip drives.
// A chip can mean such an answer too: ask for something that yours never sends so, such as
// its identity. False for no bytes.
[[nodiscard]] constexpr bool silent(std::span<const std::byte> answer) noexcept {
  if (answer.empty() || (answer[0] != std::byte{0x00} && answer[0] != std::byte{0xff}))
    return false;
  return std::ranges::all_of(answer, [&](std::byte b) { return b == answer[0]; });
}

} // namespace vtr::spi
