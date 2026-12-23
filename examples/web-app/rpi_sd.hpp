// The Pi 3B composition's SD card (decision 0080), shared by the image (rpi.cpp) and its
// simulated twin (sim/board_rpi.hpp): the card driver (libraries/storage/sd) over the
// Arasan SD host controller (hal/sdhci), the card identified at boot and its first blocks
// read, with what that found in the "sd" counter group (`/stats` on the test image, the
// serial dump on both): whether a card answered, its size in blocks, the blocks read and
// an FNV-1a digest of them (the QEMU test and the twin compare it with the digest of the
// image they put in the slot), and the controller's command and error counts. A slot
// without a card, or a read that fails, is reported and the image serves all the same.
//
// `SdHost` is sdhci::host over the board's registers (the image) or over the register
// model (the twin).
#pragma once

#include <cstdint>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/sd/card.hpp>
#include <vtr/telemetry/counters.hpp>

namespace web_app::rpi {

template <class SdHost>
class sd_reader {
public:
  using print_fn = void (*)(const char* fmt, ...) noexcept;
  static constexpr std::uint32_t boot_blocks = 8; // 4 KiB

  // FNV-1a, 32 bits, over `b` (mirrored in hyperv_disk.hpp: change both).
  static constexpr std::uint32_t digest_of(std::span<const std::byte> b) noexcept {
    std::uint32_t h = 2166136261u;
    for (std::byte x : b)
      h = (h ^ std::to_integer<std::uint32_t>(x)) * 16777619u;
    return h;
  }

  sd_reader(SdHost& h, vtr::exec::executor& ex) noexcept : hc_(&h), card_(h, ex) {}
  sd_reader(const sd_reader&) = delete;
  sd_reader& operator=(const sd_reader&) = delete;

  // Identifies the card and reads its first boot_blocks into `buf` (at least 4 KiB).
  vtr::task<void> read_at_boot(vtr::lease buf, print_fn print) {
    if (auto r = co_await card_.init({}); !r) {
      print("sd: no card (%d)\n", static_cast<int>(r.error()));
      co_return;
    }
    present_ = true;
    blocks_ = card_.info().blocks;
    // A failed read throws (decision 0096; libraries/storage/sd's README, Errors): taken here as
    // its code, reported, and the image goes on. canceled and no_buffer_space stay values.
    vtr::io::completion<std::size_t> r{std::unexpected(vtr::io::error::closed), {}};
    try {
      r = co_await card_.read_blocks(0, boot_blocks, std::move(buf));
    } catch (const vtr::failure& e) {
      r.status = std::unexpected(e.code());
    }
    if (!r.status) {
      ++read_errors_;
      print("sd: the first %u blocks cannot be read (%d)\n", boot_blocks,
            static_cast<int>(r.status.error()));
      co_return;
    }
    blocks_read_ = boot_blocks;
    digest_ = digest_of(r.buffer.bytes().first(std::size_t{boot_blocks} * 512));
    print("sd: %llu blocks, the first %u read at boot, digest %08x\n",
          static_cast<unsigned long long>(blocks_), boot_blocks, digest_);
  }

  template <class Emit>
  void report(Emit&& emit) const {
    const auto& hs = hc_->stats();
    const vtr::telemetry::counter v[] = {vtr::telemetry::gauge("present", present_ ? 1 : 0),
                                         vtr::telemetry::gauge("blocks", blocks_),
                                         {"blocks_read", blocks_read_},
                                         {"read_errors", read_errors_},
                                         vtr::telemetry::gauge("digest", digest_),
                                         {"commands", hs.commands},
                                         {"errors", hs.command_errors + hs.data_errors +
                                                        hs.command_timeouts + hs.data_timeouts +
                                                        hs.other_errors}};
    emit("sd", std::span<const vtr::telemetry::counter>(v));
  }

  [[nodiscard]] bool present() const noexcept { return present_; }
  [[nodiscard]] std::uint32_t digest() const noexcept { return digest_; }

private:
  SdHost* hc_;
  vtr::sd::card<SdHost, vtr::exec::executor> card_;
  bool present_ = false;
  std::uint64_t blocks_ = 0, blocks_read_ = 0, read_errors_ = 0;
  std::uint32_t digest_ = 0;
};

} // namespace web_app::rpi
