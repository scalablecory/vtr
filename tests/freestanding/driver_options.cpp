// Part of the freestanding link probe: drivers that 32-bit machines can use too, instantiated whole
// with every option. Header-only code is otherwise compiled only as an application uses it, and no
// image for a 32-bit preset uses these, so a mix of integer types that is an error only where
// std::uint32_t is `unsigned long` would show first at a board.
#include <cstdint>
#include <expected>
#include <span>
#include <vtr/dwc2/dwc2.hpp>
#include <vtr/dwc2/splits.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sdhci/adma2.hpp>
#include <vtr/sdhci/sdhci.hpp>
#include <vtr/usb/mass_storage.hpp>
#include <vtr/usb/root_watch.hpp>
#include <vtr/usb/shared_bus.hpp>
#include <vtr/usb/sockets.hpp>
#include <vtr/usb/stick.hpp>

// (Not an unnamed namespace: the instantiations would be local, and unused functions.)
namespace driver_options {

struct register_bus {
  std::uintptr_t base = 0;
  template <class T>
  T read(std::uint32_t offset) const noexcept {
    return *reinterpret_cast<volatile T*>(base + offset);
  }
  template <class T>
  void write(std::uint32_t offset, T value) const noexcept {
    *reinterpret_cast<volatile T*>(base + offset) = value;
  }
};

struct direct_domain {
  static constexpr bool coherent = false;
  using mapped = std::expected<vtr::dma_addr, vtr::machine::dma_error>;
  static vtr::dma_addr address(const void* data) noexcept {
    return vtr::dma_addr{reinterpret_cast<std::uintptr_t>(data)};
  }
  mapped map(const vtr::lease& buffer, vtr::machine::dma_direction) noexcept {
    return address(vtr::machine::dma_range(buffer).data());
  }
  void unmap(const vtr::lease&, vtr::machine::dma_direction) noexcept {}
  mapped map_static(std::span<const std::byte> memory) noexcept { return address(memory.data()); }
  void unmap_static(std::span<const std::byte>) noexcept {}
};

} // namespace driver_options

template class vtr::sdhci::host<vtr::sdhci::sdio_slot<
    vtr::sdhci::adma2<driver_options::register_bus, driver_options::direct_domain>>>;
template class vtr::sdhci::host<vtr::sdhci::bcm2835_emmc<driver_options::register_bus>>;
template class vtr::dwc2::host<driver_options::register_bus, driver_options::direct_domain>;
template class vtr::dwc2::host<vtr::dwc2::splits<driver_options::register_bus>,
                               driver_options::direct_domain>;
template class vtr::usb::msc::disk<
    vtr::dwc2::host<driver_options::register_bus, driver_options::direct_domain>,
    vtr::exec::executor>;

namespace driver_options {
using usb_host = vtr::dwc2::host<register_bus, direct_domain>;
using usb_buffers = vtr::fixed_buffer_pool<64, 2>;
struct ports_sink {
  void connected(vtr::usb::place, const vtr::usb::device&, std::span<const std::byte>) {}
  vtr::task<void> disconnected(vtr::usb::place) { co_return; }
  void failed(vtr::usb::place, vtr::io::error) {}
};
} // namespace driver_options

template class vtr::usb::shared_bus<driver_options::usb_host>;
template class vtr::usb::hub_device<vtr::usb::shared_bus<driver_options::usb_host>,
                                    vtr::exec::executor, driver_options::usb_buffers>;
template vtr::task<vtr::io::result<void>>
vtr::usb::enumerate_root(vtr::usb::shared_bus<driver_options::usb_host>&, driver_options::usb_host&,
                         vtr::exec::executor&, std::uint8_t, vtr::lease&, vtr::usb::device&,
                         vtr::io::cancel_token, vtr::time::duration);
template class vtr::usb::root_watcher<driver_options::usb_host, vtr::exec::executor,
                                      driver_options::ports_sink>;

namespace driver_options {
struct told {
  void connected(vtr::usb::socket, const vtr::usb::device&, std::span<const std::byte>) {}
  void disconnected(vtr::usb::socket) {}
  void failed(vtr::usb::socket, vtr::io::error) {}
};
using usb_stick = vtr::usb::stick<usb_host, vtr::exec::executor>;
} // namespace driver_options

template class vtr::usb::stick<driver_options::usb_host, vtr::exec::executor>;
template class vtr::usb::sockets<driver_options::usb_host, vtr::exec::executor,
                                 driver_options::told, driver_options::usb_stick>;
