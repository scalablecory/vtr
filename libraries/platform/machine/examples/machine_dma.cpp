// A disk driver on a board where the disk does not see the processor's cache, and what becomes of
// a buffer when the disk does not answer. Disk and board are models, so that the driver's
// mistakes show on a PC.
#include <cstddef>
#include <cstring>
#include <expected>
#include <print>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/machine/machine.hpp>
#include <vtr/machine/testing/cached_memory.hpp>
#include <vtr/machine/transfers.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace machine = vtr::machine;

namespace {
using ram = machine::testing::cached_memory<8192>; // the processor sees it through its cache
constexpr vtr::dma_addr disk_start{0xc000'0000};   // where the disk sees the beginning of it

// The disk: it reads or writes a sector of memory, now or much later.
struct disk {
  void read(vtr::dma_addr to) {
    target = to;
    done = false;
    if (!slow)
      finish();
  }
  void finish() { // it writes past the cache, as a real one does
    if (running)
      std::memcpy(memory().data(), sector, sizeof sector);
    done = running;
  }
  void write(vtr::dma_addr from) {
    target = from;
    std::memcpy(sector, memory().data(), sizeof sector);
    done = true;
  }
  void reset() { running = false, done = false; } // from here on it writes nothing

  std::span<std::byte> memory() const {
    return ram::seen_by_device(ram::start + (target - disk_start), 512);
  }
  char sector[8] = {'s', 'e', 'c', 't', 'o', 'r', ' ', '7'};
  vtr::dma_addr target{};
  bool slow = false, running = true, done = false;
};

// guide: driver
template <machine::dma_domain Memory, machine::device_order Order>
class disk_driver {
public:
  disk_driver(disk& device, Memory& memory) : disk_(device), transfers_(memory) {}
  ~disk_driver() { stop(); } // before the buffers go

  // Reads a sector into `buffer`, which stays the caller's if the disk cannot have it.
  std::expected<vtr::lease, const char*> read_sector(vtr::lease& buffer) {
    if (buffer.tailroom() < 512)
      return std::unexpected("no buffer, or too small");
    auto transfer = transfers_.device_writes(buffer);
    if (!transfer)
      return std::unexpected(describe(transfer.error()));
    transfer->give([&](vtr::dma_addr to) { disk_.read(to); });
    if (!disk_.done) // a real driver waits here, and only so long
      return std::unexpected("the disk does not answer");
    return transfer->received(512);
  }

  // The disk writes nothing after its reset: now the buffers that it had can go back.
  void stop() {
    disk_.reset();
    transfers_.device_stopped();
  }
  std::size_t held_back() const { return transfers_.held_back(); }

  // Writes the first sector of `buffer`. Null, or why not.
  const char* write_sector(vtr::lease buffer) {
    if (buffer.size() < 512)
      return "less than a sector";
    auto transfer = transfers_.device_reads(buffer);
    if (!transfer)
      return describe(transfer.error());
    transfer->give([&](vtr::dma_addr from) { disk_.write(from); });
    if (!disk_.done)
      return "the disk does not answer";
    transfer->finished(); // and the buffer goes back to its pool
    return nullptr;
  }

private:
  disk& disk_;
  machine::transfers<Memory, Order, 4> transfers_; // at most four at a time
};
// guide: end

std::string_view text(std::span<const std::byte> bytes) {
  return {reinterpret_cast<const char*>(bytes.data()), 8};
}
} // namespace

int main() {
  disk device;
  // guide: use
  // The disk reaches the first 4 KiB of the memory, and calls them 0xc0000000.
  machine::linear_dma_domain<ram> memory({ram::start, disk_start, 4096});
  vtr::buffer_pool pool(ram::bytes().first(2048), 512, 2);
  disk_driver<decltype(memory), ram::order> driver(device, memory);

  const auto read_into = [&](const char* what, vtr::lease buffer) {
    const auto sector = driver.read_sector(buffer);
    std::println("{}: {}", what, sector ? text(sector->bytes()) : sector.error());
  };
  read_into("a buffer", pool.try_acquire());
  read_into("one at 3080", vtr::lease::borrow(ram::bytes().subspan(3080, 512)));
  read_into("one at 4096", vtr::lease::borrow(ram::bytes().subspan(4096, 512)));

  device.slow = true;
  read_into("a slow disk", pool.try_acquire());
  std::println("with the disk: {}; the pool has {} of 2", driver.held_back(), pool.available());

  auto other = pool.try_acquire(); // somebody else's work goes on
  std::memcpy(other.append(512).data(), "my notes", 8);
  device.finish(); // too late, and into a buffer that nobody else has
  std::println("the other buffer: {}", text(other.bytes()));

  driver.stop();
  std::println("after a reset: {}; the pool has {} of 2", driver.held_back(), pool.available());
  if (driver.write_sector(std::move(other)) == nullptr)
    std::println("on the disk: {}", std::string_view(device.sector, 8));
  // guide: end
}
