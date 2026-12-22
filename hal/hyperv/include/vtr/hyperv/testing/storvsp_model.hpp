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

namespace model {

using vtr::hyperv::scsi_sense;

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
  void write(std::uint64_t lba, std::span<const std::byte> data, bool forced) {
    for (std::size_t at = 0; at < data.size(); at += block_bytes, ++lba) {
      const auto block = data.subspan(at, block_bytes);
      if (forced || !write_cache) {
        keep(lba, block);
        cached.erase(lba);
      } else {
        cached[lba].assign(block.begin(), block.end());
      }
    }
  }
  [[nodiscard]] std::vector<std::byte> read(std::uint64_t lba, std::uint32_t count) const {
    std::vector<std::byte> out(std::size_t{count} * block_bytes);
    for (std::uint32_t i = 0; i < count; ++i, ++lba) {
      const auto in_cache = cached.find(lba);
      if (in_cache != cached.end())
        std::ranges::copy(in_cache->second, out.begin() + i * std::ptrdiff_t{block_bytes});
      else if ((lba + 1) * block_bytes <= stable.size())
        std::copy_n(stable.begin() + static_cast<std::ptrdiff_t>(lba * block_bytes), block_bytes,
                    out.begin() + i * std::ptrdiff_t{block_bytes});
    }
    return out;
  }

private:
  void keep(std::uint64_t lba, std::span<const std::byte> data) {
    if ((lba + 1) * block_bytes <= stable.size())
      std::ranges::copy(data, stable.begin() + static_cast<std::ptrdiff_t>(lba * block_bytes));
  }
};

class storvsp {
public:
  explicit storvsp(vmbus_host& host) : host_(&host) {
    device.type = vtr::hyperv::scsi_class;
    device.instance.bytes[0] = 9;
    device.on_open = [this](vmbus_host&, host_channel&) { forget(); };
    device.on_close = [this](vmbus_host&, host_channel&) { forget(); };
    device.on_packet = [this](vmbus_host&, host_channel&, const host_packet& packet) {
      take(packet);
    };
    device.on_space = [this](vmbus_host&, host_channel&) { flush(); };
  }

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

  void take(const host_packet& packet) {
    if (packet.payload.size() != 64 || vtr::load_le32(&packet.payload[4]) != 1 ||
        (packet.flags & 1) == 0)
      return violation("a storage packet of the wrong form");
    const std::uint32_t operation = vtr::load_le32(packet.payload.data());
    if (operation == 3)
      return take_command(packet);
    if (packet.type != 6)
      violation("a set-up packet with a descriptor");
    // The next of 7, 9 until accepted, 10, 8.
    const std::uint32_t last = steps.empty() ? 0 : steps.back();
    const std::uint32_t due = last == 0 ? 7 : last == 7 || version == 0 ? 9 : last == 9 ? 10 : 8;
    if (operation != due || ready)
      violation("a set-up step out of order");
    steps.push_back(operation);
    std::vector<std::byte> answer(64);
    vtr::store_le32(answer.data(), 1);
    std::uint32_t status = 0;
    if (operation == 9) {
      const std::uint16_t asked = vtr::load_le16(&packet.payload[12]);
      proposed.push_back(asked);
      vtr::store_le16(&answer[12], asked);
      if (versions.contains(asked))
        version = asked;
      else
        status = 0xc0000059;
    } else if (operation == 10) {
      vtr::store_le32(&answer[20], 1);
      vtr::store_le32(&answer[24], max_transfer);
    } else if (operation == 8) {
      ready = true;
    }
    if (const auto found = step_status.find(operation); found != step_status.end())
      status = found->second;
    vtr::store_le32(&answer[8], status);
    if (edit)
      edit(answer);
    if (!mute.contains(operation))
      say(11, packet.transaction, answer);
  }

  void take_command(const host_packet& packet) {
    if (dropped_.erase(packet.transaction) != 0)
      return;
    const std::byte* const body = &packet.payload[12];
    command_type next{.id = packet.transaction};
    const auto byte = [body](std::size_t at) { return std::to_integer<std::uint8_t>(body[at]); };
    next.address = static_cast<std::uint16_t>(byte(6) << 8 | byte(7));
    next.direction = byte(10);
    next.transfer = vtr::load_le32(body + 12);
    std::memcpy(next.bytes.data(), body + 16, 16);
    const std::uint32_t flags = vtr::load_le32(body + 40);
    const std::uint32_t expected = next.direction == 0 ? 0x88 : next.direction == 1 ? 0x48 : 0x08;
    if (!ready || vtr::load_le16(body) != 0x34 || byte(5) != 0 || byte(9) != 0x14 ||
        next.direction > 2 || flags != expected || vtr::load_le32(body + 44) == 0)
      violation("a malformed command");
    if (packet.type == 9)
      next.memory = parts_of(packet.descriptor, next.transfer);
    else if (packet.type != 6 || next.transfer != 0)
      violation("a command without its data");
    if (next.transfer > max_transfer)
      violation("a transfer over the limit");
    if (next.direction == 0)
      next.copy = gather(next.memory);
    for (const command_type& each : held_)
      if (each.id == next.id)
        violation("an id in use");
    largest = std::max(largest, next.transfer);
    heard.push_back(std::to_integer<std::uint8_t>(next.bytes[0]));
    if (!hold)
      return carry_out(next);
    held_.push_back(std::move(next));
    deepest = std::max(deepest, held_.size());
  }

  // One range, as the hosts want it: its length, its offset, and all of its pages.
  std::vector<part> parts_of(std::span<const std::byte> descriptor, std::uint32_t transfer) {
    std::vector<part> out;
    if (descriptor.size() < 24 || vtr::load_le32(&descriptor[4]) != 1 ||
        vtr::load_le32(&descriptor[8]) != transfer || transfer == 0) {
      violation("a malformed range");
      return out;
    }
    std::uint32_t offset = vtr::load_le32(&descriptor[12]), left = transfer;
    for (std::size_t at = 16; at + 8 <= descriptor.size() && left != 0; at += 8) {
      const std::uint32_t here = std::min(left, 4096 - offset);
      out.push_back(
          {reinterpret_cast<std::byte*>(vtr::load_le64(&descriptor[at]) * 4096) + offset, here});
      left -= here;
      offset = 0;
    }
    if (left != 0 || descriptor.size() != 16 + 8 * out.size())
      violation("a range with too few pages, or too many");
    return out;
  }
  static std::vector<std::byte> gather(const std::vector<part>& memory) {
    std::vector<std::byte> out;
    for (const part& each : memory)
      out.insert(out.end(), each.from, each.from + each.bytes);
    return out;
  }

  void carry_out(const command_type& what) {
    if (what.direction == 0 && gather(what.memory) != what.copy)
      violation("data changed before the command was completed");
    const auto operation = std::to_integer<std::uint8_t>(what.bytes[0]);
    std::vector<std::byte> answer;
    scsi_ending end = execute(what, operation, answer);
    if (ending)
      ending(operation, end);
    if (edit_data)
      edit_data(answer);
    // A disk gives what fits.
    std::size_t at = 0;
    for (const part& each : what.memory) {
      if (what.direction != 1 || at >= answer.size())
        break;
      const std::size_t here = std::min(each.bytes, answer.size() - at);
      std::memcpy(each.from, answer.data() + at, here);
      at += here;
    }
    complete(what.id, end);
    if (twice)
      complete(what.id, end);
  }

public:
  void complete(std::uint64_t id, const scsi_ending& end) {
    std::vector<std::byte> packet(64);
    std::byte* const body = &packet[12];
    vtr::store_le32(packet.data(), 1);
    vtr::store_le32(&packet[8], end.host_status);
    vtr::store_le16(body, 0x34);
    body[2] = std::byte{end.adapter};
    body[3] = std::byte{end.disk};
    body[8] = std::byte{16};
    body[9] = std::byte{0x14};
    vtr::store_le32(body + 12, end.transferred);
    if (end.sense) {
      body[16] = std::byte{0x70};
      body[18] = std::byte{end.sense->key};
      body[23] = std::byte{10};
      body[28] = std::byte{end.sense->code};
      body[29] = std::byte{end.sense->qualifier};
    }
    if (edit_completion)
      edit_completion(packet);
    say(11, id, std::move(packet));
  }

private:
  scsi_ending execute(const command_type& what, std::uint8_t operation,
                      std::vector<std::byte>& answer) {
    const std::byte* const command = what.bytes.data();
    if (operation == 0xa0) { // REPORT LUNS is the target's to answer
      answer.resize(8);
      for (const auto& [address, disk] : disks) {
        if (address >> 8 != what.address >> 8)
          continue;
        answer.resize(answer.size() + 8);
        answer[answer.size() - 7] = static_cast<std::byte>(address & 0xff);
      }
      vtr::store_be32(answer.data(), static_cast<std::uint32_t>(answer.size() - 8));
      return given(answer, what);
    }
    const auto found = disks.find(what.address);
    if (found == disks.end()) {
      if (operation != 0x12)
        return {.adapter = 0x20, .disk = 2};
      answer.assign(36, std::byte{0});
      answer[0] = std::byte{0x7f};
      return given(answer, what);
    }
    scsi_disk& disk = *found->second;
    if (disk.busy > 0) {
      --disk.busy;
      return {.adapter = 4, .disk = 8};
    }
    if (!disk.attentions.empty() && operation != 0x12) {
      const scsi_sense said = disk.attentions.front();
      disk.attentions.pop_front();
      return refused_with(said);
    }
    switch (operation) {
    case 0x12:
      answer.assign(36, std::byte{0});
      answer[0] = std::byte{disk.kind};
      return given(answer, what);
    case 0x25:
      answer.resize(8);
      vtr::store_be32(answer.data(), static_cast<std::uint32_t>(
                                         std::min<std::uint64_t>(disk.blocks - 1, 0xffff'ffff)));
      vtr::store_be32(&answer[4], disk.block_bytes);
      return given(answer, what);
    case 0x9e:
      answer.resize(32);
      vtr::store_be32(answer.data(), static_cast<std::uint32_t>((disk.blocks - 1) >> 32));
      vtr::store_be32(&answer[4], static_cast<std::uint32_t>(disk.blocks - 1));
      vtr::store_be32(&answer[8], disk.block_bytes);
      return given(answer, what);
    case 0x1a:
      if (!disk.knows_caching || command[2] != std::byte{8})
        return refused_with({5, 0x24, 0}, 6);
      answer.resize(24);
      answer[0] = std::byte{23};
      answer[2] =
          static_cast<std::byte>((disk.read_only ? 0x80 : 0) | (disk.forced_writes ? 0x10 : 0));
      answer[4] = std::byte{8};
      answer[5] = std::byte{18};
      answer[6] = static_cast<std::byte>(disk.write_cache ? 4 : 0);
      return given(answer, what);
    case 0x35:
      if (disk.refuses_flush)
        return refused_with({5, 0x20, 0}, 6);
      disk.flush();
      return {};
    case 0x28:
    case 0x2a:
      return move(disk, what, vtr::load_be32(command + 2), vtr::load_be16(command + 7), answer);
    case 0x88:
    case 0x8a:
      return move(disk, what,
                  std::uint64_t{vtr::load_be32(command + 2)} << 32 | vtr::load_be32(command + 6),
                  vtr::load_be32(command + 10), answer);
    default:
      return refused_with({5, 0x20, 0}, 6);
    }
  }
  static scsi_ending given(const std::vector<std::byte>& answer, const command_type& what) {
    return {.transferred =
                static_cast<std::uint32_t>(std::min<std::size_t>(answer.size(), what.transfer))};
  }
  scsi_ending move(scsi_disk& disk, const command_type& what, std::uint64_t lba,
                   std::uint32_t count, std::vector<std::byte>& answer) {
    const bool writes = (std::to_integer<unsigned>(what.bytes[0]) & 2) != 0;
    const bool forced = (what.bytes[1] & std::byte{8}) != std::byte{0};
    if (what.transfer != std::uint64_t{count} * disk.block_bytes || writes != (what.direction == 0))
      violation("a transfer that does not match its command");
    if (forced && !disk.forced_writes)
      violation("a forced write of a disk that has none");
    if (count == 0 || lba >= disk.blocks || count > disk.blocks - lba)
      return refused_with({5, 0x21, 0}, 6);
    if (writes && disk.read_only)
      return refused_with({7, 0x27, 0});
    if (writes)
      disk.write(lba, what.copy, forced);
    else
      answer = disk.read(lba, count);
    return {.transferred = what.transfer};
  }

  vmbus_host* host_;
  std::deque<command_type> held_;
  std::set<std::uint64_t> dropped_; // before they were read
  std::deque<std::function<bool(host_channel&)>> outbox_;
};

} // namespace model
