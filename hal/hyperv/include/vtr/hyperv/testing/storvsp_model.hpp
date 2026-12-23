// A simulated storage controller, on the simulated VMBus host (vmbus_host.hpp), for tests of
// the storage driver. The sources are in decision 0203.
//
// Models: the set-up steps and their order, which OpenVMM enforces; SCSI commands on any number
// of disks, read from and written to the guest's own memory; a write cache that a power loss
// empties, flushes and forced writes; REPORT LUNS; the answers for an address with nothing
// behind it, OpenVMM's; things a disk has to say first (unit attentions).
// Faults: commands never completed, or held back until a test lets them go; completed twice;
// completions edited before they go; a disk that is busy, or gone.
// What a guest must not do is recorded in the host's `violations`, among it changing or
// releasing the data of a command the host has not completed.
// Does not model: subchannels, resets, IDE and Fibre Channel, protection information.
#pragma once

#include "vmbus_host.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <utility>
#include <vector>
#include <vtr/core/endian.hpp>
#include <vtr/hyperv/storvsc_message.hpp>

namespace vtr::hyperv::testing {

using hyperv::scsi_sense; // what a disk has to say

// How the model ends a command. The defaults are a success.
struct scsi_ending {
  std::uint8_t adapter = 1, disk = 0;
  std::uint32_t host_status = 0;
  std::uint32_t transferred = 0;
  std::optional<scsi_sense> sense = {};
};
inline scsi_ending refused_with(scsi_sense sense, std::uint8_t adapter = 4) {
  return {.adapter = static_cast<std::uint8_t>(adapter | 0x80), .disk = 2, .sense = sense};
}

// A disk: what is safe on it, and what is only in its cache.
struct scsi_disk {
  explicit scsi_disk(std::uint64_t count = 256, std::uint32_t bytes = 512)
      : blocks(count), block_bytes(bytes), stable(std::min<std::uint64_t>(count, 4096) * bytes) {}
  std::uint64_t blocks; // the data of those past the first 4096 is not kept
  std::uint32_t block_bytes;
  std::vector<std::byte> stable;
  std::map<std::uint64_t, std::vector<std::byte>> cached; // by block
  std::uint8_t kind = 0;                                  // of INQUIRY: 5 is a DVD drive
  bool read_only = false, write_cache = true, forced_writes = true, knows_caching = true;
  bool refuses_flush = false;
  std::deque<scsi_sense> attentions; // each ends one command that is not carried out
  int busy = 0;                      // so many more commands are told "later"
  int flushes = 0;

  void lose_power() { cached.clear(); }
  void flush() {
    for (const auto& [lba, data] : cached)
      keep(lba, data);
    cached.clear();
    ++flushes;
  }
  void write(std::uint64_t lba, std::span<const std::byte> data, bool forced);
  [[nodiscard]] std::vector<std::byte> read(std::uint64_t lba, std::uint32_t count) const;

private:
  void keep(std::uint64_t lba, std::span<const std::byte> data) {
    if ((lba + 1) * block_bytes <= stable.size())
      std::ranges::copy(data, stable.begin() + static_cast<std::ptrdiff_t>(lba * block_bytes));
  }
};

// The controller. Its `device` is what a test offers on the host, which must outlive it, as
// each disk attached must.
class storvsp {
public:
  explicit storvsp(vmbus_host& host);

  host_device device;

  // --- how this host does things -------------------------------------------------------
  std::set<std::uint16_t> versions = {0x0200, 0x0402, 0x0501, 0x0600};
  std::uint32_t max_transfer = 0x40000;
  std::map<std::uint16_t, scsi_disk*> disks; // by target * 256 + unit

  // --- faults --------------------------------------------------------------------------
  std::set<std::uint32_t> mute;                       // set-up steps
  std::map<std::uint32_t, std::uint32_t> step_status; // of set-up steps
  std::function<void(std::vector<std::byte>&)> edit;  // every answer to one
  // How a command ends, once it was carried out as this model does.
  std::function<void(std::uint8_t operation, scsi_ending&)> ending;
  std::function<void(std::vector<std::byte>&)> edit_completion; // a command's, as bytes
  std::function<void(std::vector<std::byte>&)> edit_data;       // what it gives
  bool hold = false;  // completes no command until `release`; it is carried out only then
  bool twice = false; // every completion comes again

  // --- what a test reads ---------------------------------------------------------------
  std::vector<std::uint16_t> proposed;
  std::vector<std::uint8_t> heard; // the operation of every command
  std::vector<std::uint32_t> steps;
  std::uint32_t largest = 0; // transfer, in bytes
  std::size_t deepest = 0;   // held at once
  std::uint16_t version = 0;
  bool ready = false;
  [[nodiscard]] std::size_t held() const { return held_.size(); }
  [[nodiscard]] std::size_t count(std::uint8_t operation) const {
    return static_cast<std::size_t>(std::ranges::count(heard, operation));
  }
  [[nodiscard]] std::uint64_t held_id(std::size_t index) const { return held_[index].id; }
  host_channel* channel() { return host_->channel_of(device); }
  // Whether a command not completed has data there.
  [[nodiscard]] bool holds(const std::byte* memory, std::size_t bytes) const {
    return std::ranges::any_of(held_, [&](const command_type& each) {
      return std::ranges::any_of(each.memory, [&](const part& piece) {
        return piece.from < memory + bytes && memory < piece.from + piece.bytes;
      });
    });
  }

  // --- what a test does ----------------------------------------------------------------
  void attach(scsi_disk& disk, std::uint8_t unit, std::uint8_t target = 0) {
    disks[static_cast<std::uint16_t>(target << 8 | unit)] = &disk;
  }
  void detach(std::uint8_t unit, std::uint8_t target = 0) {
    disks.erase(static_cast<std::uint16_t>(target << 8 | unit));
  }
  // Carries out and completes the commands held back, or the first `most`.
  void release(std::size_t most = ~std::size_t{0}) {
    while (most-- != 0 && !held_.empty()) {
      const command_type next = std::move(held_.front());
      held_.pop_front();
      carry_out(next);
    }
  }
  // Drops a command held back, whatever became of it: a test completes it, or nobody does. One
  // that has not been read from the ring yet is dropped when it is.
  void drop(std::uint64_t id) {
    if (std::erase_if(held_, [&](const command_type& each) { return each.id == id; }) == 0)
      dropped_.insert(id);
  }
  void drop_all() { held_.clear(); }
  // A packet of the host's own.
  void say(std::uint16_t type, std::uint64_t id, std::vector<std::byte> payload) {
    outbox_.push_back([this, type, id, payload = std::move(payload)](host_channel& to) {
      return host_->send(to, type, 0, id, {}, payload);
    });
    flush();
  }
  void say_operation(std::uint32_t operation) {
    std::vector<std::byte> packet(64);
    vtr::store_le32(packet.data(), operation);
    say(6, 0, std::move(packet));
  }

private:
  struct part {
    std::byte* from;
    std::size_t bytes;
  };
  struct command_type {
    std::uint64_t id = 0;
    std::uint16_t address = 0;
    std::array<std::byte, 16> bytes{};
    std::uint8_t direction = 0;
    std::uint32_t transfer = 0;
    std::vector<part> memory = {};
    std::vector<std::byte> copy = {}; // of what a write is to write
  };

  void violation(const char* what) { host_->violations.emplace_back(what); }

  void forget() {
    steps.clear();
    version = 0;
    ready = false;
    held_.clear();
    dropped_.clear();
    outbox_.clear();
  }
  void flush() {
    host_channel* const to = channel();
    while (to != nullptr && to->open && !outbox_.empty() && outbox_.front()(*to))
      outbox_.pop_front();
  }

  void take(const host_packet& packet);

  void take_command(const host_packet& packet);

  // One range, as the hosts want it: its length, its offset, and all of its pages.
  std::vector<part> parts_of(std::span<const std::byte> descriptor, std::uint32_t transfer);
  static std::vector<std::byte> gather(const std::vector<part>& memory) {
    std::vector<std::byte> out;
    for (const part& each : memory)
      out.insert(out.end(), each.from, each.from + each.bytes);
    return out;
  }

  void carry_out(const command_type& what);

public:
  void complete(std::uint64_t id, const scsi_ending& end);

private:
  scsi_ending execute(const command_type& what, std::uint8_t operation,
                      std::vector<std::byte>& answer);
  static scsi_ending given(const std::vector<std::byte>& answer, const command_type& what) {
    return {.transferred =
                static_cast<std::uint32_t>(std::min<std::size_t>(answer.size(), what.transfer))};
  }
  scsi_ending move(scsi_disk& disk, const command_type& what, std::uint64_t lba,
                   std::uint32_t count, std::vector<std::byte>& answer);

  vmbus_host* host_;
  std::deque<command_type> held_;
  std::set<std::uint64_t> dropped_; // before they were read
  std::deque<std::function<bool(host_channel&)>> outbox_;
};

} // namespace vtr::hyperv::testing

#include <vtr/hyperv/testing/detail/storvsp_model_impl.hpp> // IWYU pragma: export
