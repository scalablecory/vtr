// The storage driver on the simulated controller of storvsp_model.hpp, in virtual time, with
// one disk opened by default; also the fixture of the block_device contract suite. Operations
// run the loop until they end and say how, as text: "ok", the value's name, or the failure.
#pragma once

#include "vmbus_fixture.hpp"
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/hyperv/storvsc.hpp>
#include <vtr/hyperv/testing/storvsp_model.hpp>
#include <vtr/io/testing/block_contract.hpp>

namespace model {

inline std::string said(hv::storvsc_error code) { return hv::describe(code); }
inline std::string said(vtr::errc code) { return std::string(vtr::to_string(code)); }

// Page-aligned leases for a disk's data. Releasing one that the controller still has is a
// violation; the storage is freed with this object.
class data_memory {
public:
  static constexpr std::size_t leases = 96;
  data_memory(vmbus_host& host, storvsp& port) : host_(&host), port_(&port) {}
  vtr::lease take(std::size_t bytes = std::size_t{64} << 10) {
    if (free() == 0)
      return {};
    auto& block = blocks_.emplace_back(std::make_unique<block_type>());
    block->owner = this;
    block->bytes = bytes;
    block->pages = std::make_unique<hv::page[]>((bytes + 4095) / 4096);
    ++out_;
    return {block->pages[0].bytes, static_cast<std::uint32_t>(bytes),
            [](void* context, std::byte* storage) noexcept {
              const block_type& released = *static_cast<block_type*>(context);
              --released.owner->out_;
              if (released.owner->port_->holds(storage, released.bytes))
                released.owner->host_->violations.emplace_back("released data the host has");
            },
            block.get()};
  }
  [[nodiscard]] std::size_t free() const { return leases - out_; }
  [[nodiscard]] std::size_t out() const { return out_; }

private:
  struct block_type {
    data_memory* owner = nullptr;
    std::unique_ptr<hv::page[]> pages;
    std::size_t bytes = 0;
  };
  vmbus_host* host_;
  storvsp* port_;
  std::vector<std::unique_ptr<block_type>> blocks_;
  std::size_t out_ = 0;
};

// What became of one operation started and not waited for.
struct pending_result {
  std::string how; // empty while it is under way
  std::vector<std::byte> data;
};

struct storvsc_fixture : bus_fixture<> {
  using device_type = hv::storvsc_disk;

  storvsp port{host};
  scsi_disk medium;
  data_memory data{host, port};
  std::unique_ptr<hv::storvsc> controller; // on the heap, where ASan sees a use after its end
  std::optional<hv::storvsc_disk> disk;
  std::size_t lost = 0; // leases a test expects never to come back

  explicit storvsc_fixture(scsi_disk first = scsi_disk{}) : medium(std::move(first)) {
    host.add(port.device);
    port.attach(medium, 0);
    controller = std::make_unique<hv::storvsc>(ex, *bus, interrupts);
    disk.emplace(*controller, hv::scsi_address{});
  }
  // Whatever a test did, a stop gets everything back.
  ~storvsc_fixture() {
    if (controller)
      CHECK_EQ(stop(), std::string("ok"));
    disk.reset();
    controller.reset();
    CHECK_EQ(data.out(), lost);
  }

  void run_all(vtr::task<void> work) {
    vtr::exec::run(ex, std::move(work), loop, *bus, interrupts, *controller);
  }
  void pass(vtr::time::duration span) { run_all(sleeping(ex, span)); }

  std::string start(std::size_t ring_pages = 8, std::size_t out_pages = 4,
                    vtr::io::cancel_token token = {}) {
    std::string how;
    const hv::channel_offer offer = offered(hv::scsi_class);
    run_all(starting(*controller, offer, memory.take(ring_pages),
                     {.vp = 3, .out_ring_bytes = out_pages * 4096}, token, how));
    return how;
  }
  // Starts without waiting for the end, which `out` tells of later.
  void begin_start(std::string& out, vtr::time::duration reply_timeout) {
    const hv::channel_offer offer = offered(hv::scsi_class);
    vtr::start_detached(
        starting(*controller, offer, memory.take(8),
                 {.vp = 3, .out_ring_bytes = 4 * 4096, .reply_timeout = reply_timeout}, {}, out));
  }
  std::string stop() {
    std::string how;
    run_all(stopping(*controller, returned, how));
    return how;
  }
  std::string open(hv::storvsc_disk& which, vtr::io::cancel_token token = {},
                   std::size_t scratch = 4096) {
    std::string how;
    run_all(opening(which, data.take(scratch), token, how));
    return how;
  }
  std::string open(vtr::io::cancel_token token = {}) { return open(*disk, token); }
  // Started and opened.
  std::string ready() {
    const std::string how = start();
    return how == "ok" ? open() : how;
  }

  // Blocks of a pattern of `seed`.
  vtr::lease filled(std::uint32_t blocks, std::uint8_t seed) {
    return filled(blocks, seed, medium.block_bytes);
  }
  vtr::lease filled(std::uint32_t blocks, std::uint8_t seed, std::uint32_t block_bytes) {
    vtr::lease out = data.take(std::size_t{blocks} * block_bytes);
    const auto bytes = pattern(std::size_t{blocks} * block_bytes, seed);
    std::ranges::copy(bytes, out.append(static_cast<std::uint32_t>(bytes.size())).begin());
    return out;
  }
  static std::vector<std::byte> pattern(std::size_t bytes, std::uint8_t seed) {
    std::vector<std::byte> out(bytes);
    for (std::size_t i = 0; i < bytes; ++i)
      out[i] = static_cast<std::byte>(seed + i * 7 + (i >> 9));
    return out;
  }

  // Operations a test starts and looks at later. Each lives until it ends.
  void begin_write(pending_result& out, std::uint64_t lba, std::uint32_t blocks, std::uint8_t seed,
                   vtr::io::block_write option = vtr::io::block_write::none) {
    vtr::start_detached(writing(*disk, lba, filled(blocks, seed), option, out));
  }
  void begin_read(pending_result& out, std::uint64_t lba, std::uint32_t blocks) {
    vtr::start_detached(
        reading(*disk, lba, blocks, data.take(std::size_t{blocks} * medium.block_bytes), out));
  }
  void begin_flush(pending_result& out) { vtr::start_detached(flushing(*disk, out)); }

  std::string write(std::uint64_t lba, std::uint32_t blocks, std::uint8_t seed,
                    vtr::io::block_write option = vtr::io::block_write::none) {
    pending_result result;
    run_all(writing(*disk, lba, filled(blocks, seed), option, result));
    return result.how;
  }
  std::string read(std::uint64_t lba, std::uint32_t blocks, std::vector<std::byte>& out_data) {
    pending_result result;
    run_all(
        reading(*disk, lba, blocks, data.take(std::size_t{blocks} * medium.block_bytes), result));
    out_data = std::move(result.data);
    return result.how;
  }
  std::string flush() {
    pending_result result;
    run_all(flushing(*disk, result));
    return result.how;
  }
  // Whether the disk itself, not its cache, has blocks as filled(blocks, seed) had them.
  [[nodiscard]] bool safe(std::uint64_t lba, std::uint32_t blocks, std::uint8_t seed) const {
    const auto want = pattern(std::size_t{blocks} * medium.block_bytes, seed);
    return std::equal(want.begin(), want.end(),
                      medium.stable.begin() +
                          static_cast<std::ptrdiff_t>(lba * medium.block_bytes));
  }

  // --- the contract suite's --------------------------------------------------------------
  hv::storvsc_disk& device() { return *disk; }
  vtr::lease buffer() { return data.take(); }
  std::size_t buffers_free() const { return data.free(); }
  void lose_unflushed() { medium.lose_power(); }
  // A medium error, whose completion gives the lease back. After a rescind the controller
  // keeps the leases in flight, as the host may still use them: the data tests have that.
  void fail_device() {
    port.ending = [](std::uint8_t, scsi_ending& ending) { ending = refused_with({3, 0x11, 0}); };
  }
  bool run(vtr::task<void> work) {
    run_all(std::move(work));
    return true;
  }

  static vtr::task<void> writing(hv::storvsc_disk& disk, std::uint64_t lba, vtr::lease buffer,
                                 vtr::io::block_write option, pending_result& out) {
    try {
      const std::size_t bytes = buffer.size();
      const auto done = co_await disk.write_blocks(lba, std::move(buffer), {}, option);
      CHECK(!done.status || *done.status == bytes);
      out.how = done.status ? "ok" : said(done.status.error());
    } catch (const vtr::failure& failure) {
      out.how = failure.what();
    }
  }
  static vtr::task<void> reading(hv::storvsc_disk& disk, std::uint64_t lba, std::uint32_t blocks,
                                 vtr::lease buffer, pending_result& out) {
    try {
      const auto done = co_await disk.read_blocks(lba, blocks, std::move(buffer));
      out.data.assign(done.buffer.bytes().begin(), done.buffer.bytes().end());
      out.how = done.status ? "ok" : said(done.status.error());
    } catch (const vtr::failure& failure) {
      out.how = failure.what();
    }
  }
  static vtr::task<void> flushing(hv::storvsc_disk& disk, pending_result& out) {
    try {
      const auto done = co_await disk.flush();
      out.how = done ? "ok" : said(done.error());
    } catch (const vtr::failure& failure) {
      out.how = failure.what();
    }
  }

private:
  static vtr::task<void> sleeping(vtr::exec::executor& ex, vtr::time::duration span) {
    (void)co_await ex.sleep_for(span);
  }
  static vtr::task<void> starting(hv::storvsc& controller, hv::channel_offer offer,
                                  vtr::lease rings, hv::storvsc_config config,
                                  vtr::io::cancel_token token, std::string& out) {
    try {
      const bool done = co_await controller.start(offer, std::move(rings), config, token);
      out = done ? "ok" : "canceled";
    } catch (const vtr::failure& failure) {
      out = failure.what();
    }
  }
  static vtr::task<void> stopping(hv::storvsc& controller, vtr::lease& out_rings,
                                  std::string& out) {
    try {
      out_rings = co_await controller.stop();
      out = "ok";
    } catch (const vtr::failure& failure) {
      out = failure.what();
    }
  }
  static vtr::task<void> opening(hv::storvsc_disk& which, vtr::lease scratch,
                                 vtr::io::cancel_token token, std::string& out) {
    try {
      const bool done = co_await which.open(std::move(scratch), token);
      out = done ? "ok" : "canceled";
    } catch (const vtr::failure& failure) {
      out = failure.what();
    }
  }
};

} // namespace model
