// A register window whose layout the test (or the fuzzer) writes: the capability registers
// say where the operational, runtime and doorbell registers and the extended capabilities
// are (xHCI 1.2, 5.3 and 7), and this model counts every access outside the window or off
// a dword boundary. The rest is memory, but for what init waits on: HCRST and CNR are clear
// as soon as they are set, HCHalted follows Run/Stop, and pages are 4 KiB. No rings run, no
// port connects: sim_xhci.hpp is the controller.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vtr/xhci/spec.hpp>

namespace vtr::xhci::testing {

class caps_model {
public:
  // `bytes`: the window's size, a multiple of 4; every register starts at zero.
  explicit caps_model(std::uint32_t bytes)
      : words_(std::make_unique<std::uint32_t[]>(bytes / 4)), bytes_(bytes) {}

  // Initial contents (before the driver runs).
  void set(std::uint32_t off, std::uint32_t v) { words_[off / 4] = v; }
  [[nodiscard]] std::uint32_t get(std::uint32_t off) const { return words_[off / 4]; }
  [[nodiscard]] std::uint32_t window() const { return bytes_; }

  unsigned accesses = 0;
  unsigned outside = 0; // accesses past the window, or not dword aligned
  // The controller starts only once it was told to stop again, and then runs on: HCHalted
  // reads 1 while Run/Stop is set and 0 after.
  bool late_start = false;
  bool gone = false; // it left the bus: every read is all ones

  struct bus_type {
    caps_model* model;
    template <class T>
    T read(std::uint32_t off) noexcept {
      static_assert(sizeof(T) == 4);
      return model->read32(off);
    }
    template <class T>
    void write(std::uint32_t off, T v) noexcept {
      static_assert(sizeof(T) == 4);
      model->write32(off, v);
    }
  };
  bus_type bus() noexcept { return {this}; }

private:
  bool inside(std::uint32_t off) noexcept {
    ++accesses;
    if (off % 4 == 0 && std::uint64_t{off} + 4 <= bytes_)
      return true;
    ++outside;
    return false;
  }
  std::uint32_t operational() const noexcept { return bytes_ < 4 ? 0 : words_[0] & 0xff; }
  std::uint32_t read32(std::uint32_t off) noexcept {
    if (!inside(off) || gone)
      return 0xffffffffu;
    if (off >= cap::bytes) {
      if (off == operational() + op::usbcmd)
        return command_;
      if (off == operational() + op::usbsts) {
        const bool run = (command_ & bits::cmd_run) != 0;
        return (late_start && started_ ? !run : run) ? 0 : bits::sts_hch;
      }
      if (off == operational() + op::pagesize)
        return 1;
    }
    return words_[off / 4];
  }
  void write32(std::uint32_t off, std::uint32_t v) noexcept {
    if (!inside(off) || off < cap::bytes) // the capability registers are read-only
      return;
    if (off == operational() + op::usbcmd) {
      command_ = v & ~bits::cmd_hcrst;
      started_ = started_ || (v & bits::cmd_run) != 0;
    } else
      words_[off / 4] = v;
  }

  std::unique_ptr<std::uint32_t[]> words_;
  std::uint32_t bytes_;
  std::uint32_t command_ = 0;
  bool started_ = false; // Run/Stop was set at some time
};

} // namespace vtr::xhci::testing
