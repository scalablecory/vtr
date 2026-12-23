// The bodies of storvsp_model.hpp's functions. Their declarations and contracts are in
// `../storvsp_model.hpp`, which includes this file at its end; included first, it includes
// storvsp_model.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/hyperv/testing/storvsp_model.hpp> // IWYU pragma: keep

namespace vtr::hyperv::testing {

inline void scsi_disk::write(std::uint64_t lba, std::span<const std::byte> data, bool forced) {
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

inline std::vector<std::byte> scsi_disk::read(std::uint64_t lba, std::uint32_t count) const {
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

inline storvsp::storvsp(vmbus_host& host) : host_(&host) {
  device.type = vtr::hyperv::scsi_class;
  device.instance.bytes[0] = 9;
  device.on_open = [this](vmbus_host&, host_channel&) { forget(); };
  device.on_close = [this](vmbus_host&, host_channel&) { forget(); };
  device.on_packet = [this](vmbus_host&, host_channel&, const host_packet& packet) {
    take(packet);
  };
  device.on_space = [this](vmbus_host&, host_channel&) { flush(); };
}

inline void storvsp::take(const host_packet& packet) {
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

inline void storvsp::take_command(const host_packet& packet) {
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

inline auto storvsp::parts_of(std::span<const std::byte> descriptor, std::uint32_t transfer)
    -> std::vector<part> {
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

inline void storvsp::carry_out(const command_type& what) {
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

inline void storvsp::complete(std::uint64_t id, const scsi_ending& end) {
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

inline scsi_ending storvsp::execute(const command_type& what, std::uint8_t operation,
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

inline scsi_ending storvsp::move(scsi_disk& disk, const command_type& what, std::uint64_t lba,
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

} // namespace vtr::hyperv::testing
