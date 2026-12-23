// A mass storage disk over a simulated stick, for the tests of the class driver and of each
// controller (hosted): enumeration and start, the requests with their failures caught, and what
// the block contract suite (vtr/io/testing/block_contract.hpp) asks of a fixture.
//
// `Bed` is the controller under test with its model. It gives:
//   ex                                    the executor (an io::timer_service)
//   host()                                the usb::host_controller
//   void plug(standard_function&), void unplug()
//   task<io::result<speed>> reset_port()  waits for the device and resets its port
//   bool run(task<void>)                  drives everything until the task ends
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/mass_storage.hpp>
#include <vtr/usb/testing/sim_storage.hpp>

namespace vtr::usb::testing {

// Eight buffers of 64 KiB, aligned to 4096 bytes.
class storage_buffers {
public:
  static constexpr std::size_t count = 8;
  static constexpr std::uint32_t bytes_each = 65536;
  // An empty lease when every buffer is out.
  lease take() {
    for (auto& s : slots_)
      if (!s.out) {
        s.out = true;
        return lease(s.memory, bytes_each, &give_back, &s);
      }
    return {};
  }
  [[nodiscard]] std::size_t available() const {
    std::size_t n = 0;
    for (const auto& s : slots_)
      n += !s.out;
    return n;
  }

private:
  struct slot {
    alignas(4096) std::byte memory[bytes_each];
    bool out = false;
  };
  static void give_back(void* ctx, std::byte*) noexcept { static_cast<slot*>(ctx)->out = false; }
  std::array<slot, count> slots_{};
};

// How a request ended: its value or value-class error, or what it threw. `kind` is
// out_of_space, which no disk throws, for one that did not end within the bed's bound.
struct storage_outcome {
  io::completion<std::size_t> done{std::unexpected(io::error::closed), {}};
  io::testing::thrown kind = io::testing::thrown::none;
  [[nodiscard]] bool ok() const {
    return done.status.has_value() && kind == io::testing::thrown::none;
  }
  [[nodiscard]] io::error code() const { return done.status.error(); }
};

// The bed with a stick plugged in and a disk for it, not started.
template <class Bed>
struct storage_rig : Bed {
  using host_type = std::remove_cvref_t<decltype(std::declval<Bed&>().host())>;
  using timer_type = std::remove_cvref_t<decltype(std::declval<Bed&>().ex)>;
  using device_type = msc::disk<host_type, timer_type>;

  explicit storage_rig(storage_options shape = {}) : stick(shape), drive(this->host(), this->ex) {
    this->plug(stick);
  }

  storage_model stick;
  storage_buffers buffers;
  usb::device function;
  device_type drive;
  std::uint8_t next_address = 1;

  // The contract suite's fixture.
  device_type& device() { return drive; }
  lease buffer() { return buffers.take(); }
  std::size_t buffers_free() const { return buffers.available(); }
  void lose_unflushed() { stick.lose_unflushed(); }
  void fail_device() { this->unplug(); }

  // Resets the port, enumerates the stick and starts the disk on it.
  io::result<void> start() {
    io::result<void> out = std::unexpected(io::error::closed);
    if (!this->run(start_task(*this, out)))
      return std::unexpected(io::error::timed_out);
    return out;
  }
  io::result<void> find_medium(io::cancel_token stop = {}) {
    io::result<void> out = std::unexpected(io::error::closed);
    if (!this->run(find_task(*this, stop, out)))
      return std::unexpected(io::error::timed_out);
    return out;
  }
  storage_outcome read(std::uint64_t lba, std::uint32_t count = 1, io::cancel_token stop = {}) {
    storage_outcome out;
    if (!this->run(read_task(*this, lba, count, stop, out)))
      out.kind = io::testing::thrown::out_of_space;
    return out;
  }
  // `count` blocks of the byte `value`.
  storage_outcome write(std::uint64_t lba, std::uint32_t count, std::uint8_t value,
                        io::block_write how = io::block_write::none) {
    storage_outcome out;
    if (!this->run(write_task(*this, lba, count, value, how, out)))
      out.kind = io::testing::thrown::out_of_space;
    return out;
  }
  storage_outcome flush() {
    storage_outcome out;
    if (!this->run(flush_task(*this, out)))
      out.kind = io::testing::thrown::out_of_space;
    return out;
  }
  // Whether the block at `lba` reads as `value` throughout.
  bool reads_as(std::uint64_t lba, std::uint8_t value) {
    const auto r = read(lba);
    if (!r.ok())
      return false;
    for (const std::byte b : r.done.buffer.bytes())
      if (b != std::byte{value})
        return false;
    return true;
  }

  static task<void> start_task(storage_rig& rig, io::result<void>& out) {
    const auto speed = co_await rig.reset_port();
    if (!speed) {
      out = std::unexpected(speed.error());
      co_return;
    }
    lease scratch = rig.buffer();
    out = co_await enumerate(rig.host(), rig.ex, *speed, rig.next_address++, scratch, rig.function,
                             {});
    if (!out)
      co_return;
    const auto read = co_await read_configuration(rig.host(), rig.ex, rig.function, 0, scratch, {});
    const auto f = msc::find_storage(scratch.bytes());
    if (!read || !f) {
      out = std::unexpected(io::error::unsupported);
      co_return;
    }
    out = co_await rig.drive.start(rig.function, *f, {});
  }
  static task<void> find_task(storage_rig& rig, io::cancel_token stop, io::result<void>& out) {
    out = co_await rig.drive.find_medium(stop);
  }
  static task<void> read_task(storage_rig& rig, std::uint64_t lba, std::uint32_t count,
                              io::cancel_token stop, storage_outcome& out) {
    try {
      out.done = co_await rig.drive.read_blocks(lba, count, rig.buffer(), stop);
    } catch (const vtr::failure& e) {
      out = {{std::unexpected(e.code()), {}}, io::testing::kind_of(e)};
    }
  }
  static task<void> write_task(storage_rig& rig, std::uint64_t lba, std::uint32_t count,
                               std::uint8_t value, io::block_write how, storage_outcome& out) {
    lease data = rig.buffer();
    const std::uint32_t n = count * rig.stick.o_.block_size;
    std::memset(data.append(n).data(), value, n);
    try {
      out.done = co_await rig.drive.write_blocks(lba, std::move(data), {}, how);
    } catch (const vtr::failure& e) {
      out = {{std::unexpected(e.code()), {}}, io::testing::kind_of(e)};
    }
  }
  static task<void> flush_task(storage_rig& rig, storage_outcome& out) {
    try {
      const auto r = co_await rig.drive.flush();
      if (r)
        out.done.status = std::size_t{0};
      else
        out.done.status = std::unexpected(r.error());
    } catch (const vtr::failure& e) {
      out = {{std::unexpected(e.code()), {}}, io::testing::kind_of(e)};
    }
  }
};

} // namespace vtr::usb::testing
