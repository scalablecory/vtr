// A simulated virtual machine with virtio disks and network cards, for the tests of virtio::disk
// and virtio::card and a program's own. Not for images. It stands where a platform's pci::host
// does, and is one of exec::run's sources:
//
//   sim::world world;
//   virtio::testing::sim_pc pc(world);
//   const std::size_t disk = pc.add_disk({.device = {.capacity_sectors = 1'000'000}});
//   virtio::disk drive(pc, time);
//   exec::run(time, work(drive, pc.line(0)), world, pc, drive);
//
// The devices are sim_blk_device and sim_net_model in the slots of pci::testing::sim_slots. They
// are reached by the calls of the transport concept and not by registers: which registers a call
// uses is pci_transport's own test. A disk answers `latency` after a request. A card gets frames by
// deliver(), and keeps in card(n).sent what it was given.
//
// An answer whose interrupt arrives wakes the program. One whose interrupt does not (none is
// programmed, or the line is broken) is there only when the program looks later: as it is on a
// real machine, where it came just after the last look.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <span>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/core/panic.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/machine/testing/host_dma.hpp>
#include <vtr/pci/testing/sim_pc.hpp>
#include <vtr/time/time.hpp>
#include <vtr/virtio/pci_transport.hpp>
#include <vtr/virtio/testing/sim_blk_device.hpp>
#include <vtr/virtio/testing/sim_net_model.hpp>
#include <vtr/virtio/transport.hpp>

namespace vtr::virtio::testing {

// A disk of the simulated machine: what it is, and the faults that it has.
struct sim_disk_options {
  std::string_view text{}; // what its first bytes are; the others are 0
  sim_blk_device::options device{};
  time::duration latency = time::microseconds(100);
  bool interrupts = true;
  bool mute = false; // it takes requests and never answers
};
// A network card. It does not cut large frames.
struct sim_card_options {
  sim_net_model::options device{.features = sim_net_model::options{}.features &
                                            ~(feature::net_host_tso4 | feature::net_host_tso6)};
  bool interrupts = true;
};

namespace detail {

// The transport concept's calls, whatever device is behind them.
class sim_function {
public:
  virtual bool reset() = 0;
  virtual std::uint8_t status() = 0;
  virtual void set_status(std::uint8_t to) = 0;
  virtual std::uint64_t device_features() = 0;
  virtual void set_driver_features(std::uint64_t chosen) = 0;
  virtual std::uint16_t queue_max(std::uint16_t queue) = 0;
  virtual bool setup_queue(std::uint16_t queue, std::uint16_t size, dma_addr descriptors,
                           dma_addr driver, dma_addr device, std::uint16_t vector) = 0;
  virtual void enable_queue(std::uint16_t queue) = 0;
  virtual bool set_config_vector(std::uint16_t vector) = 0;
  virtual void notify(std::uint16_t queue) = 0;
  virtual std::uint8_t config8(std::uint16_t offset) = 0;
  virtual std::uint16_t config16(std::uint16_t offset) = 0;
  virtual std::uint32_t config32(std::uint16_t offset) = 0;
  virtual std::uint8_t config_generation() = 0;
  virtual bool set_msix(unsigned entry, machine::msi_message message) = 0;

protected:
  ~sim_function() = default;
};

} // namespace detail

// The transport of a device in the simulated machine. After a reset() that is false for want of a
// device the other calls panic.
class sim_registers {
public:
  bool reset() noexcept { return to_ != nullptr && to_->reset(); }
  std::uint8_t status() noexcept { return at().status(); }
  void set_status(std::uint8_t to) noexcept { at().set_status(to); }
  std::uint64_t device_features() noexcept { return at().device_features(); }
  void set_driver_features(std::uint64_t chosen) noexcept { at().set_driver_features(chosen); }
  std::uint16_t queue_max(std::uint16_t queue) noexcept { return at().queue_max(queue); }
  bool setup_queue(std::uint16_t queue, std::uint16_t size, dma_addr descriptors, dma_addr driver,
                   dma_addr device, std::uint16_t vector) noexcept {
    return at().setup_queue(queue, size, descriptors, driver, device, vector);
  }
  void enable_queue(std::uint16_t queue) noexcept { at().enable_queue(queue); }
  bool set_config_vector(std::uint16_t vector) noexcept { return at().set_config_vector(vector); }
  void notify(std::uint16_t queue) noexcept { at().notify(queue); }
  std::uint8_t config8(std::uint16_t offset) noexcept { return at().config8(offset); }
  std::uint16_t config16(std::uint16_t offset) noexcept { return at().config16(offset); }
  std::uint32_t config32(std::uint16_t offset) noexcept { return at().config32(offset); }
  std::uint8_t config_generation() noexcept { return at().config_generation(); }
  std::uint8_t isr() noexcept { return 0; }
  bool set_msix(unsigned entry, machine::msi_message message) noexcept {
    return at().set_msix(entry, message);
  }

  // For sim_pc only.
  explicit sim_registers(detail::sim_function* to = nullptr) noexcept : to_(to) {}

private:
  [[nodiscard]] detail::sim_function& at() const noexcept {
    VTR_ASSERT(to_ != nullptr);
    return *to_;
  }
  detail::sim_function* to_;
};
static_assert(wide_config_transport<sim_registers>);

// The machine (above). `World` is a sim::world. It outlives the machine, and runs none of its
// events after the machine's end.
template <class World>
class sim_pc : public pci::testing::sim_pc<World, machine::testing::host_dma,
                                           machine::testing::host_dma_ref> {
  using base =
      pci::testing::sim_pc<World, machine::testing::host_dma, machine::testing::host_dma_ref>;

public:
  // The driver's registers here (detail/machine_function.hpp), and how it finds them.
  using virtio_registers = sim_registers;
  [[nodiscard]] bool find_registers(pci::address place, sim_registers& out) noexcept {
    for (std::size_t n = 0; n < functions_.size(); ++n)
      if (place == this->place(n)) {
        auto function = this->function(place);
        if (function.read_bar(0).base.value == 0)
          return false;
        function.set_command(pci::cmd::memory);
        out = sim_registers(functions_[n]);
        return true;
      }
    return false;
  }

  explicit sim_pc(World& world) : base(world) {}

  // Puts a device into the next slot, and gives the slot's number, which counts from 0.
  std::size_t add_disk(const sim_disk_options& chosen = {}) {
    const std::size_t n = functions_.size();
    disks_.emplace_back(*this, n, chosen);
    enter(disks_.back(), pci_device_blk_modern, 0x010000, chosen.interrupts);
    return n;
  }
  std::size_t add_card(const sim_card_options& chosen = {}) {
    const std::size_t n = functions_.size();
    cards_.emplace_back(*this, n, chosen);
    enter(cards_.back(), pci_device_net_modern, 0x020000, chosen.interrupts);
    return n;
  }

  // An interrupt line, for disk_options::interrupt.
  [[nodiscard]] machine::msi_message line(unsigned number) const noexcept {
    return {this->slots.line_address(number), this->slots.line_data(number)};
  }

  // --- faults, beside the base's ---
  // The device has met an error that it cannot recover from (2.1.2), and says so.
  void give_up(std::size_t slot) { slots_[slot]->give_up(); }
  void plug(std::size_t slot) {
    base::plug(slot);
    slots_[slot]->plugged();
  }
  // A disk answers none of the requests that it gets from now on, or answers again.
  void mute(std::size_t slot, bool silent = true) { find_disk(slot).mute(silent); }
  // A card's cable.
  void cable(std::size_t slot, bool in) { find_card(slot).cable(in); }

  // Brings a frame to a card, now.
  void deliver(std::size_t slot, std::span<const std::byte> frame) {
    find_card(slot).arrive({frame.begin(), frame.end()});
  }

  // --- what it saw ---
  // The model of a device, with its options and the rules that the driver broke.
  [[nodiscard]] sim_blk_device& disk(std::size_t slot) { return find_disk(slot).device; }
  [[nodiscard]] sim_net_model& card(std::size_t slot) { return find_card(slot).device; }
  // Whether the device may use the bus.
  [[nodiscard]] bool has_bus(std::size_t slot) const { return slots_[slot]->dma; }

  // --- an event source ---
  // Shows what came without an interrupt before now.
  bool poll() {
    bool any = false;
    for (occupant* each : slots_)
      any = each->show_silent(this->world().now()) || any;
    return any;
  }

private:
  static constexpr std::uint32_t registers_size = 0x4000;

  // What a slot does whatever its device is.
  class occupant : public pci::testing::sim_card {
  public:
    std::uint32_t read32(std::uint32_t) override { return 0; }
    void write32(std::uint32_t, std::uint32_t) override {}
    virtual void give_up() = 0;
    virtual void plugged() = 0;
    virtual bool show_silent(time::instant now) = 0;
    bool dma = false; // it may use the bus

  protected:
    ~occupant() = default;
  };

  // A device in its slot. `Device` is one of the two models.
  template <class Device>
  class filled : public occupant, public testing::detail::sim_function {
  public:
    filled(sim_pc& of, std::size_t number, const typename Device::options& what)
        : device(what), pc_(&of), number_(number) {}
    [[nodiscard]] std::size_t number() const noexcept { return number_; }

    bool reset() override {
      config_vector_ = no_vector;
      queue_vector_ = no_vector;
      forget();
      was_reset_ = device.reset();
      return was_reset_;
    }
    std::uint8_t status() override { return device.status(); }
    void set_status(std::uint8_t to) override { device.set_status(to); }
    std::uint64_t device_features() override { return device.device_features(); }
    void set_driver_features(std::uint64_t chosen) override { device.set_driver_features(chosen); }
    std::uint16_t queue_max(std::uint16_t queue) override { return device.queue_max(queue); }
    bool setup_queue(std::uint16_t queue, std::uint16_t size, dma_addr descriptors, dma_addr driver,
                     dma_addr used, std::uint16_t vector) override {
      if (queue == 0)
        queue_vector_ = vector;
      return device.setup_queue(queue, size, descriptors, driver, used, vector);
    }
    void enable_queue(std::uint16_t queue) override { device.enable_queue(queue); }
    bool set_config_vector(std::uint16_t vector) override {
      config_vector_ = vector;
      return device.set_config_vector(vector);
    }
    void notify(std::uint16_t queue) override {
      if (device.gone)
        return; // the write goes nowhere
      if (!this->dma)
        device.violations.push_back("a notification of a device that may not use the bus");
      else
        device.notify(queue);
    }
    std::uint8_t config8(std::uint16_t offset) override { return device.config8(offset); }
    std::uint16_t config16(std::uint16_t offset) override { return device.config16(offset); }
    std::uint32_t config32(std::uint16_t offset) override {
      if constexpr (wide_config_transport<Device>)
        return device.config32(offset);
      else
        return 0;
    }
    std::uint8_t config_generation() override { return device.config_generation(); }
    bool set_msix(unsigned entry, machine::msi_message message) override {
      return pc_->send_interrupts(pc_->place(number_), message.address, message.data, entry) ==
             pci::interrupt_kind::msix;
    }

    // --- the slot ---
    void bus_master(bool on) override {
      if (on && !this->dma && !was_reset_)
        device.violations.push_back("the bus was given to a device before its reset");
      this->dma = on;
    }
    void pulled() override {
      device.gone = true;
      was_reset_ = false;
      forget();
    }
    void plugged() override {
      device.gone = false;
      (void)device.reset(); // without a driver, so was_reset_ stays
    }
    void give_up() override {
      device.enter_needs_reset();
      configuration_changed();
    }

    Device device;

  protected:
    ~filled() = default;
    // What was on its way is gone.
    virtual void forget() = 0;
    void configuration_changed() {
      if (config_vector_ != no_vector)
        (void)pc_->wake(number_, config_vector_);
    }
    // Whether an interrupt of the queue would arrive.
    [[nodiscard]] bool heard() const {
      return queue_vector_ != no_vector && pc_->slots.reaches(number_, queue_vector_);
    }
    // Does `show`, which shows the driver something, with the interrupt that it asks for.
    template <class Show>
    void tell(Show show) {
      const unsigned before = device.interrupts;
      show();
      if (device.interrupts != before)
        (void)pc_->wake(number_, queue_vector_);
    }

    sim_pc* pc_;
    std::size_t number_;
    std::uint16_t queue_vector_ = no_vector, config_vector_ = no_vector;
    bool was_reset_ = false; // by a driver, since it has its power
    time::instant silent_since_{};
  };

  class disk_slot final : public filled<sim_blk_device> {
  public:
    using filled<sim_blk_device>::device;
    disk_slot(sim_pc& of, std::size_t number, const sim_disk_options& chosen)
        : filled<sim_blk_device>(of, number, chosen.device), latency_(chosen.latency),
          mute_(chosen.mute) {
      VTR_ASSERT(chosen.text.size() <= device.disk.size());
      std::ranges::copy(std::as_bytes(std::span(chosen.text)), device.disk.begin());
      device.hold = true;
    }
    void mute(bool silent) { mute_ = silent; }
    void notify(std::uint16_t queue) override {
      const std::size_t before = device.pending();
      filled<sim_blk_device>::notify(queue);
      for (std::size_t i = before; i < device.pending() && !mute_; ++i)
        this->pc_->world().after(latency_, [this, life = life_] {
          if (life == life_)
            answer();
        });
    }
    bool show_silent(time::instant now) override {
      if (silent_ == 0 || now <= this->silent_since_)
        return false;
      for (; silent_ != 0; --silent_)
        device.release_one();
      return true;
    }

  private:
    void forget() override {
      ++life_;
      silent_ = 0;
    }
    void answer() {
      if (silent_ == 0 && this->heard()) {
        this->tell([this] { device.release_one(); });
        return;
      }
      ++silent_;
      this->silent_since_ = this->pc_->world().now();
    }

    time::duration latency_;
    bool mute_;
    std::uint64_t life_ = 0; // counts what makes the disk forget its requests
    std::size_t silent_ = 0; // answers that are due, and that nobody was told of
  };

  class card_slot final : public filled<sim_net_model> {
  public:
    using filled<sim_net_model>::device;
    card_slot(sim_pc& of, std::size_t number, const sim_card_options& chosen)
        : filled<sim_net_model>(of, number, chosen.device) {}
    void arrive(std::vector<std::byte> frame) {
      if (!this->dma)
        return;
      if (silent_.empty() && this->heard()) {
        this->tell([&] { (void)device.deliver(frame); });
        return;
      }
      silent_.push_back(std::move(frame));
      this->silent_since_ = this->pc_->world().now();
    }
    void cable(bool in) {
      device.link = in;
      this->configuration_changed();
    }
    bool show_silent(time::instant now) override {
      if (silent_.empty() || now <= this->silent_since_)
        return false;
      for (const auto& frame : std::exchange(silent_, {}))
        (void)device.deliver(frame);
      return true;
    }

  private:
    void forget() override { silent_.clear(); }

    std::deque<std::vector<std::byte>> silent_; // frames that nobody was told of
  };

  template <class Slot>
  void enter(Slot& added, std::uint16_t device, std::uint32_t class_code, bool interrupts) {
    this->slots.add(
        added, {.vendor = pci_vendor,
                .device = device,
                .class_code = class_code,
                .bytes = registers_size,
                .interrupts = interrupts ? pci::interrupt_kind::msix : pci::interrupt_kind::none,
                .table_offset = registers_size / 2});
    slots_.push_back(&added);
    functions_.push_back(&added);
  }
  [[nodiscard]] disk_slot& find_disk(std::size_t slot) {
    for (disk_slot& each : disks_)
      if (each.number() == slot)
        return each;
    vtr::panic("virtio::testing::sim_pc: no disk in this slot");
  }
  [[nodiscard]] card_slot& find_card(std::size_t slot) {
    for (card_slot& each : cards_)
      if (each.number() == slot)
        return each;
    vtr::panic("virtio::testing::sim_pc: no card in this slot");
  }

  std::deque<disk_slot> disks_;
  std::deque<card_slot> cards_;
  std::vector<occupant*> slots_; // by number
  std::vector<testing::detail::sim_function*> functions_;
};

template <class World>
sim_pc(World&) -> sim_pc<World>;

} // namespace vtr::virtio::testing
