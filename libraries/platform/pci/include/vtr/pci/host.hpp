// A machine's PCI as one object, for the drivers that start with one call (decision 0246):
//
//   auto pc = platform::pci_devices();             // a platform hands it out
//   for (const pci::address place : pc.all(nvme::is_drive))
//     ...
//   if (const auto place = pc.first(nvme::is_drive))
//     ...
//
// It has the way to the configuration space, the host bridge, the mapping of registers and the
// DMA domain. `all` finds what firmware has numbered, as `enumerate` does; nothing is assigned.
//
// A driver calls `open`, which gives it a function's registers in an `opened`, and
// `send_interrupts`. It keeps the `opened`, whose start_dma() and stop_dma() let the function read
// and write memory and end that. The host outlives every `opened` that it gave, and does not move.
//
// `Map` is the platform's machine::mmio_mapper: it takes a physical address and a size and gives
// the registers there, as a pointer to device memory, or null. A simulated machine's gives an
// object with `read<T>(offset)` and `write<T>(offset, value)` that is false for null.
#pragma once

#include <bit>
#include <concepts>
#include <cstdint>
#include <iterator>
#include <optional>
#include <type_traits>
#include <utility>
#include <vtr/core/address.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/pci/pci.hpp>

namespace vtr::pci {

// Why a function's registers cannot be had.
enum class open_error : std::uint8_t {
  absent,       // nothing answers at the address
  no_registers, // the BAR is not there, not memory, or too small
  unreachable,  // firmware gave it no address, or the bridge or the mapper does not reach it
};
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(open_error why) noexcept {
  switch (why) {
  case open_error::absent:
    return "there is no device in this place: is it plugged in?";
  case open_error::no_registers:
    return "the device does not have the registers that its kind has";
  case open_error::unreachable:
    return "the processor cannot reach the device's registers: did the firmware set it up?";
  }
  return "unknown error";
}
constexpr vtr::errc to_errc(open_error why) noexcept {
  return why == open_error::absent ? vtr::errc::not_connected : vtr::errc::unsupported;
}
inline constexpr vtr::error_domain open_error_domain{
    "pci", [](std::uint16_t why) noexcept { return describe(static_cast<open_error>(why)); }};
constexpr const vtr::error_domain& domain_of(open_error) noexcept { return open_error_domain; }

// The addresses that a device's BARs have. 0: none is known.
struct bar_addresses {
  bus_addr registers{};
  bus_addr table{}; // of its MSI-X table, where that has a BAR of its own
};

// Which registers a driver needs.
struct register_window {
  unsigned bar = 0;
  std::uint64_t least = 0;                // bytes: a smaller BAR is refused
  std::uint64_t most = ~std::uint64_t{0}; // bytes: of a larger BAR only these are mapped
  // What opened::bus() said before, for a device that was pulled out and is back: its BARs read
  // 0, and get these addresses again.
  bar_addresses before{};
};

// How a function tells the processor that it has done something.
enum class interrupt_kind : std::uint8_t { none, msi, msix };
// The name that the specification gives it.
[[nodiscard]] constexpr const char* describe(interrupt_kind how) noexcept {
  switch (how) {
  case interrupt_kind::msix:
    return "MSI-X";
  case interrupt_kind::msi:
    return "MSI";
  case interrupt_kind::none:
    break;
  }
  return "none";
}

namespace detail {

// The registers behind a pointer to device memory.
class pointer_registers {
public:
  explicit pointer_registers(volatile void* base = nullptr) noexcept
      : base_(static_cast<volatile std::uint8_t*>(base)) {}
  explicit operator bool() const noexcept { return base_ != nullptr; }
  template <class T>
  [[nodiscard]] T read(std::uint64_t offset) const noexcept {
    return *reinterpret_cast<volatile const T*>(base_ + offset);
  }
  template <class T>
  void write(std::uint64_t offset, T value) const noexcept {
    *reinterpret_cast<volatile T*>(base_ + offset) = value;
  }

private:
  volatile std::uint8_t* base_;
};

template <class Map>
using mapped_by = std::invoke_result_t<Map&, phys_addr, std::uint64_t>;
template <class Map>
using registers_of = std::conditional_t<std::convertible_to<mapped_by<Map>, volatile void*>,
                                        pointer_registers, mapped_by<Map>>;

} // namespace detail

// A function whose registers are mapped. A register past them, and every register of one that
// was not opened, reads all ones, as a missing device's does, and a write there goes nowhere.
template <config_access C, class Registers>
class opened {
public:
  opened() noexcept = default;
  opened(device<C> function, Registers registers, std::uint64_t size,
         const bar_addresses& bus) noexcept
      : function_(function), registers_(registers), size_(size), bus_(bus) {}

  // `offset` is a multiple of T's size.
  template <class T>
  [[nodiscard]] T read(std::uint32_t offset) const noexcept {
    return offset + std::uint64_t{sizeof(T)} <= size_ ? registers_.template read<T>(offset)
                                                      : static_cast<T>(~T{0});
  }
  template <class T>
  void write(std::uint32_t offset, T value) const noexcept {
    if (offset + std::uint64_t{sizeof(T)} <= size_)
      registers_.template write<T>(offset, value);
  }
  [[nodiscard]] std::uint64_t size() const noexcept { return size_; }
  // The BARs' addresses, for register_window::before.
  [[nodiscard]] bar_addresses bus() const noexcept { return bus_; }

  // Lets the function read and write memory, and send its interrupts. stop_dma() ends both: what
  // it wrote before is in memory when stop_dma() returns, and nothing comes after.
  void start_dma() noexcept {
    if (function_)
      function_->set_command(cmd::bus_master);
  }
  void stop_dma() noexcept {
    if (!function_)
      return;
    function_->set_command(0, cmd::bus_master);
    (void)function_->read16(reg::command); // its answer comes after all that the function wrote
  }

private:
  std::optional<device<C>> function_;
  Registers registers_{};
  std::uint64_t size_ = 0;
  bar_addresses bus_{};
};

// The functions that `Match` takes, one after another: what `host::all` gives, for one `for`
// loop. A bus is scanned when the loop reaches it, each once, in the order of their numbers. No
// count is too large, and nothing is stored but which buses are left.
template <config_access C, class Match>
class places {
public:
  places(C& config, Match match) noexcept : config_(&config), match_(std::move(match)) {}

  // Where the loop is, in `places` itself: one loop at a time.
  class iterator {
  public:
    using value_type = address;
    using difference_type = std::ptrdiff_t;
    explicit iterator(places* of = nullptr) noexcept : of_(of) {}
    address operator*() const noexcept { return of_->at_; }
    iterator& operator++() {
      if (!of_->next())
        of_ = nullptr;
      return *this;
    }
    void operator++(int) { ++*this; }
    friend bool operator==(const iterator& i, std::default_sentinel_t) noexcept {
      return i.of_ == nullptr;
    }

  private:
    places* of_;
  };
  [[nodiscard]] iterator begin() { return iterator(next() ? this : nullptr); }
  [[nodiscard]] std::default_sentinel_t end() const noexcept { return {}; }

private:
  // Goes to the next function that `match_` takes. False when there is none.
  bool next();
  bool next_bus() noexcept;

  C* config_;
  [[no_unique_address]] Match match_;
  address at_{};
  std::uint8_t bus_ = 0;
  std::uint8_t device_ = 0;    // up to 32
  std::uint8_t function_ = 0;  // the next one of this device to look at
  std::uint8_t functions_ = 1; // how many it has
  detail::bus_set waiting_{};  // buses to scan, all above `bus_`: so none is scanned twice
};

// The object (above). `Dma` is the machine::dma_domain that all functions share.
template <config_access C, class Map, class Dma>
class host {
public:
  using config_type = C;
  using dma_type = Dma;
  using place_type = address;
  using opened_type = opened<C, detail::registers_of<Map>>;

  // Copies the four: `bridge` may be a temporary.
  host(C config, const host_bridge& bridge, Map map, Dma dma) noexcept
      : config_(std::move(config)), bridge_(bridge), map_(std::move(map)), dma_(std::move(dma)) {}
  host(const host&) = delete;
  host& operator=(const host&) = delete;

  // The functions for which `match(const device<C>&)` is true, for a `for` loop.
  template <class Match>
  [[nodiscard]] places<C, Match> all(Match match) noexcept {
    return {config_, std::move(match)};
  }
  // The first of them.
  template <class Match>
  [[nodiscard]] std::optional<address> first(Match match) {
    for (const address place : all(std::move(match)))
      return place;
    return std::nullopt;
  }

  // The function at `place`, to read its configuration.
  [[nodiscard]] device<C> function(address place) noexcept { return {config_, place}; }

  // --- for drivers ---

  // Maps the registers of the function at `place`. It decodes memory after that; its DMA and its
  // interrupts are off, whoever had it before. While it looks at the BAR the function decodes
  // nothing, so no driver runs on it.
  // Throws: `io_failure` (not_connected) if nothing answers there; `invalid_argument`
  // (unsupported) for the other open_errors.
  [[nodiscard]] opened_type open(address place, const register_window& wanted);

  // Has the function write `data` to `where` at each interrupt of its vector `vector`: by MSI-X,
  // or by MSI where it has no MSI-X, and then for its vector 0 alone. `none`, and nothing changed,
  // where it can do neither. After open(), which switched its interrupts off.
  [[nodiscard]] interrupt_kind send_interrupts(address place, dma_addr where, std::uint32_t data,
                                               unsigned vector = 0) noexcept;

  // Memory as every function here sees it.
  [[nodiscard]] Dma& dma() noexcept { return dma_; }

  // For a driver whose registers lie in several BARs, which open() cannot give (virtio's): how the
  // bridge turns the address of a BAR into the processor's, and what maps that.
  [[nodiscard]] const host_bridge& bridge() const noexcept { return bridge_; }
  [[nodiscard]] Map& mapper() noexcept { return map_; }

private:
  using registers_type = detail::registers_of<Map>;
  [[nodiscard]] registers_type map(bus_addr at, std::uint64_t size) noexcept;
  // The address of the function's BAR `number`, which reads as `found`. A BAR that has lost it
  // gets `before`.
  static bus_addr settle(device<C>& function, unsigned number, const bar& found,
                         bus_addr before) noexcept;

  C config_;
  host_bridge bridge_;
  [[no_unique_address]] Map map_;
  [[no_unique_address]] Dma dma_;
};

} // namespace vtr::pci

#include <vtr/pci/detail/host_impl.hpp> // IWYU pragma: export
