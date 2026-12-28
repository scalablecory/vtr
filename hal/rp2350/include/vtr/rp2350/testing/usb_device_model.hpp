// The USB controller as a device (datasheet 12.7), for the driver's tests: its registers, its 4 kB
// of memory, and its end of a cable (vtr/usb_device/testing/wire.hpp). Not for images.
//
// Offsets and bits are the data sheet's, written here as numbers and not taken from the driver, so
// that one mistake is not made twice.
//
// **Time.** The processor runs at 150 MHz and the controller at 48 MHz. Each access of the program
// takes cycles, and they pass on the wire: a packet can arrive between any two accesses.
//
// **What the program must not do** goes to `complaints`, as text: the available bit or the stall
// bit together with the rest of a buffer control register or less than one 48 MHz cycle after it
// (12.7.3.7.1), a buffer changed while the controller has it, an alias of the memory, an access
// while the block is in reset.
//
// **What the data sheet leaves open** is a knob below, and the driver has to live with each value.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/regs/regs.hpp>
#include <vtr/usb_device/testing/wire.hpp>

namespace vtr::rp2350::testing {

// The controller (above). It stands on a wire: `usb_device_model usb; wire cable(usb);
// usb.on(cable);`.
class usb_device_model final : public usb_device::testing::port {
public:
  // Processor cycles that a read and a write take.
  unsigned read_cycles = 3, write_cycles = 1;
  // Ticks of 48 MHz: from the end of a packet until its flag is seen; from one word of a setup
  // packet to the next in memory, and to its flag; from an abort until it is safe.
  std::uint64_t flag_ticks = 2, setup_ticks = 1, abort_ticks = 2;
  // From a buffer's flag until its control is written back: 12.7.3.8.2 gives the order alone.
  std::uint64_t control_ticks = 1;
  bool abort_never_ends = false;
  // Whether EP_ABORT_DONE is set also for an abort that the program has given up meanwhile.
  bool abort_done_stays = false;
  // Whether an abort in the middle of an OUT transaction refuses its data (NAK) or lets them in.
  bool abort_stops_data = true;
  // Whether a repeated OUT packet, whose toggle is the last one's, is acknowledged as USB 2.0
  // (8.6.4) wants it. The data sheet tells of its error bit alone.
  bool acknowledges_repeats = true;
  // Whether a bus reset puts the device's address to 0. The data sheet does not say so.
  bool reset_clears_address = false;
  // Whether the interrupt of a changed suspend state cannot be cleared: 12.7.5 says that a write
  // to SUSPENDED clears it, and that SUSPENDED is read only.
  bool suspend_sticks = false;
  std::vector<std::string> complaints{};

  // The program's side: the registers at 0x50110000 and the memory at 0x50100000.
  class register_bus {
  public:
    register_bus() noexcept = default;
    explicit register_bus(usb_device_model& of) noexcept : of_(&of) {}
    template <regs::word T>
    T read(std::uint32_t offset) noexcept {
      return static_cast<T>(of_->read_register(offset, sizeof(T)));
    }
    template <regs::word T>
    void write(std::uint32_t offset, T value) noexcept {
      of_->write_register(offset, sizeof(T), static_cast<std::uint32_t>(value));
    }

  private:
    usb_device_model* of_ = nullptr;
  };
  // And the memory's.
  class memory_bus {
  public:
    memory_bus() noexcept = default;
    explicit memory_bus(usb_device_model& of) noexcept : of_(&of) {}
    template <regs::word T>
    T read(std::uint32_t offset) noexcept {
      return static_cast<T>(of_->read_memory(offset, sizeof(T)));
    }
    template <regs::word T>
    void write(std::uint32_t offset, T value) noexcept {
      of_->write_memory(offset, sizeof(T), static_cast<std::uint32_t>(value));
    }

  private:
    usb_device_model* of_ = nullptr;
  };
  [[nodiscard]] register_bus registers() noexcept { return register_bus(*this); }
  [[nodiscard]] memory_bus memory() noexcept { return memory_bus(*this); }

  // The wire whose time the program's accesses are. It outlives the model's use.
  void on(usb_device::testing::wire& cable) noexcept { cable_ = &cable; }
  // The program computes for so many cycles.
  void compute(std::uint64_t cycles);
  // The same, where a whole board gives the wire its time (read_cycles and write_cycles are 0).
  void computed(std::uint64_t cycles) noexcept {
    cycles_ += cycles;
    passed_ = cycles_ * 48 / 150;
  }
  // The block's reset (RESETS): held, and released. The registers have their values of the data
  // sheet then, and the memory has noise.
  void hold_in_reset(bool held);
  // Whether the line USBCTRL_IRQ (14) is up: it ends the processor's sleep.
  [[nodiscard]] bool interrupts() const noexcept { return (raised() & inte_) != 0; }
  // What a register holds, and a word of the memory, without a side effect or time.
  [[nodiscard]] std::uint32_t address() const noexcept { return address_; }
  [[nodiscard]] std::uint32_t enabled_interrupts() const noexcept { return inte_; }
  [[nodiscard]] std::uint32_t peek_memory(std::uint32_t offset) const noexcept;

  // The wire's side (port).
  [[nodiscard]] bool attached() const noexcept override;
  void bus_reset(bool on) noexcept override;
  void frame(std::uint16_t number) noexcept override;
  usb_device::testing::answer arrived(usb_device::testing::token what, std::uint8_t address,
                                      std::uint8_t endpoint,
                                      usb_device::testing::payload& reply) noexcept override;
  usb_device::testing::answer data(const usb_device::testing::payload& packet) noexcept override;
  void answered(bool acknowledged) noexcept override;
  void pass(std::uint64_t ticks) noexcept override;

private:
  friend class register_bus;
  friend class memory_bus;

  // What the hardware does a little later.
  struct later {
    enum class kind : std::uint8_t {
      setup_word,
      setup_flag,
      buffer_flag,
      buffer_control,
      reset_flag,
      abort_done
    };
    kind what;
    std::uint64_t due; // in ticks
    std::uint32_t at, value;
  };

  std::uint32_t read_register(std::uint32_t offset, std::size_t size);
  void write_register(std::uint32_t offset, std::size_t size, std::uint32_t value);
  std::uint32_t read_memory(std::uint32_t offset, std::size_t size);
  void write_memory(std::uint32_t offset, std::size_t size, std::uint32_t value);
  void check_buffer_control(std::uint32_t word, std::uint32_t before, std::uint32_t after);

  [[nodiscard]] std::uint32_t raised() const noexcept;
  [[nodiscard]] std::uint32_t half(std::uint32_t offset) const noexcept;
  void set_half(std::uint32_t offset, std::uint32_t value) noexcept;
  // Of an endpoint: its bit in BUFF_STATUS and the like, its buffer control, its buffer.
  static constexpr unsigned index_of(unsigned number, bool in) noexcept {
    return 2 * number + (in ? 0 : 1);
  }
  static constexpr std::uint32_t control_of(unsigned index) noexcept { return 0x80 + 4 * index; }
  [[nodiscard]] std::uint32_t buffer_of(unsigned index) const noexcept;
  [[nodiscard]] bool enabled(unsigned index) const noexcept;
  void finish(unsigned index, std::uint32_t control) noexcept;
  void schedule(later::kind what, std::uint64_t ticks, std::uint32_t at, std::uint32_t value);
  void happen(const later& one);
  void complain(std::string what) { complaints.push_back(std::move(what)); }

  usb_device::testing::wire* cable_ = nullptr;
  std::array<std::uint8_t, 4096> memory_{};
  std::array<std::uint64_t, 32> written_{}; // the cycle of the last write to a buffer control
  std::vector<later> pending_{};
  std::uint64_t cycles_ = 0; // of the processor
  std::uint64_t passed_ = 0; // ticks of them that the wire has had
  std::uint64_t now_ = 0;    // ticks
  std::uint64_t quiet_ = 0;  // ticks since a frame
  std::uint32_t address_ = 0, main_ = 0x4, sie_ = 0x8000, status_ = 0, buffers_ = 0, abort_ = 0,
                abort_done_ = 0, stall_arm_ = 0, muxing_ = 1, power_ = 0, inte_ = 0, frame_ = 0;
  bool held_ = true; // in reset
  bool suspended_ = false, suspend_changed_ = false, frame_came_ = false;
  // The transaction that runs: the endpoint's index, or none.
  static constexpr unsigned nobody = 99;
  // The longest transaction, in ticks: a token's data that never came end after it.
  static constexpr std::uint64_t longest = 2'500;
  void ended() noexcept; // the transaction, whatever came of it
  unsigned running_ = nobody;
  std::uint64_t since_ = 0; // ticks: when it began
  usb_device::testing::token token_ = usb_device::testing::token::in;
  unsigned aborted_running_ = nobody; // an abort that waits for the end of that transaction
};

} // namespace vtr::rp2350::testing

#include <vtr/rp2350/testing/detail/usb_device_model_impl.hpp> // IWYU pragma: export
