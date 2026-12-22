// The storage controller's packets and the SCSI commands in them: written field by field, and
// parsed from private copies.
#include <algorithm>
#include <bit>
#include <vtr/core/endian.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/hyperv/storvsc_message.hpp>

namespace vtr::hyperv {

namespace {

// A packet: operation, flags and status, then what the operation has, from byte 12.
constexpr std::uint32_t wants_completion = 1;
constexpr std::size_t flags_at = 4, status_at = 8, body_at = 12;
// Of a set-up step's body.
constexpr std::size_t version_at = body_at, max_transfer_at = body_at + 12;
// Of a command's: the result comes back in the same places, the sense where the command was.
constexpr std::size_t command_body_bytes = 0x34;
constexpr std::size_t adapter_status_at = body_at + 2, disk_status_at = body_at + 3,
                      target_at = body_at + 6, lun_at = body_at + 7,
                      command_length_at = body_at + 8, sense_length_at = body_at + 9,
                      direction_at = body_at + 10, transfer_at = body_at + 12,
                      command_at = body_at + 16, srb_flags_at = body_at + 40,
                      timeout_at = body_at + 44;
static_assert(body_at + command_body_bytes == storage_packet_bytes);

// Windows' flags of a request, and its timeout, as Linux and FreeBSD set them.
constexpr std::uint32_t no_synchronous_transfer = 0x08, data_in = 0x40, data_out = 0x80;
constexpr std::uint32_t host_timeout_seconds = 60;

constexpr std::uint8_t check_condition = 0x02, disk_busy = 0x08, task_set_full = 0x28;

std::uint8_t byte_at(std::span<const std::byte> from, std::size_t at) noexcept {
  return std::to_integer<std::uint8_t>(from[at]);
}

// Sense data comes in two formats, told apart by the first byte.
std::optional<scsi_sense> parse_sense(std::span<const std::byte> sense) noexcept {
  if (sense.size() < 4)
    return std::nullopt;
  const std::uint8_t format = byte_at(sense, 0) & 0x7f;
  if (format == 0x72)
    return scsi_sense{static_cast<std::uint8_t>(byte_at(sense, 1) & 0xf), byte_at(sense, 2),
                      byte_at(sense, 3)};
  if (format != 0x70)
    return std::nullopt; // 0x71 and 0x73 are about an earlier command
  const auto key = static_cast<std::uint8_t>(byte_at(sense, 2) & 0xf);
  if (sense.size() < 14)
    return scsi_sense{.key = key};
  return scsi_sense{key, byte_at(sense, 12), byte_at(sense, 13)};
}

scsi_verdict judge_sense(const scsi_sense& sense) noexcept {
  switch (sense.key) {
  case 0x2: // not ready
    if (sense.code == 0x04)
      return scsi_verdict::busy;                                           // becoming ready
    return sense.code == 0x3a ? scsi_verdict::gone : scsi_verdict::failed; // no medium
  case 0x5:                                                                // illegal request
    return sense.code == 0x21 ? scsi_verdict::out_of_range : scsi_verdict::refused;
  case 0x6: // unit attention
    if (sense.code == 0x29)
      return scsi_verdict::reset;
    // The medium may be another, or the INQUIRY data is.
    if (sense.code == 0x28 || (sense.code == 0x3f && sense.qualifier == 0x03))
      return scsi_verdict::replaced;
    return sense.code == 0x2a || sense.code == 0x3f ? scsi_verdict::changed
                                                    : scsi_verdict::attention;
  case 0x7: // data protect
    return scsi_verdict::read_only;
  default:
    return scsi_verdict::failed;
  }
}

scsi_command command(std::uint8_t operation, std::uint8_t length, scsi_direction direction,
                     std::uint32_t transfer) noexcept {
  scsi_command out{.length = length, .direction = direction, .transfer_bytes = transfer};
  out.bytes[0] = std::byte{operation};
  return out;
}

void store_be64(std::byte* to, std::uint64_t value) noexcept {
  store_be32(to, static_cast<std::uint32_t>(value >> 32));
  store_be32(to + 4, static_cast<std::uint32_t>(value));
}
std::uint64_t load_be64(const std::byte* from) noexcept {
  return std::uint64_t{load_be32(from)} << 32 | load_be32(from + 4);
}

// READ and WRITE differ in the operation alone.
scsi_command transfer(std::uint8_t operation_10, std::uint8_t operation_16,
                      scsi_direction direction, std::uint64_t lba, std::uint32_t count,
                      std::uint32_t bytes) noexcept {
  if (lba <= 0xffff'ffff && lba + count - 1 <= 0xffff'ffff && count <= 0xffff) {
    scsi_command out = command(operation_10, 10, direction, bytes);
    store_be32(&out.bytes[2], static_cast<std::uint32_t>(lba));
    store_be16(&out.bytes[7], static_cast<std::uint16_t>(count));
    return out;
  }
  scsi_command out = command(operation_16, 16, direction, bytes);
  store_be64(&out.bytes[2], lba);
  store_be32(&out.bytes[10], count);
  return out;
}

std::optional<scsi_capacity> capacity(std::uint64_t last, std::uint32_t block_bytes) noexcept {
  if (block_bytes < 512 || !std::has_single_bit(block_bytes) || last == ~std::uint64_t{0})
    return std::nullopt;
  return scsi_capacity{last + 1, block_bytes};
}

} // namespace

// --- packets ----------------------------------------------------------------------------

storage_packet write_storage_step(storage_operation operation, std::uint16_t word) noexcept {
  storage_packet out{};
  store_le32(&out[0], static_cast<std::uint32_t>(operation));
  store_le32(&out[flags_at], wants_completion);
  store_le16(&out[version_at], word);
  return out;
}

storage_packet write_storage_command(scsi_address address, const scsi_command& command) noexcept {
  VTR_ASSERT(command.length <= command.bytes.size());
  // A command's body begins with its length.
  storage_packet out = write_storage_step(storage_operation::execute, command_body_bytes);
  out[target_at] = std::byte{address.target};
  out[lun_at] = std::byte{address.lun};
  out[command_length_at] = std::byte{command.length};
  out[sense_length_at] = std::byte{sense_bytes_max};
  out[direction_at] = static_cast<std::byte>(command.direction);
  store_le32(&out[transfer_at], command.transfer_bytes);
  std::ranges::copy(command.bytes, &out[command_at]);
  std::uint32_t flags = no_synchronous_transfer;
  if (command.direction != scsi_direction::none)
    flags |= command.direction == scsi_direction::read ? data_in : data_out;
  store_le32(&out[srb_flags_at], flags);
  store_le32(&out[timeout_at], host_timeout_seconds);
  return out;
}

storage_operation storage_operation_of(std::span<const std::byte> packet) noexcept {
  return static_cast<storage_operation>(packet.size() < 4 ? 0 : load_le32(packet.data()));
}

std::optional<storage_reply> parse_storage_reply(std::span<const std::byte> packet) noexcept {
  if (packet.size() < storage_packet_bytes ||
      storage_operation_of(packet) != storage_operation::complete)
    return std::nullopt;
  return storage_reply{load_le32(&packet[status_at]), load_le16(&packet[version_at]),
                       load_le32(&packet[max_transfer_at])};
}

std::optional<scsi_result> parse_scsi_result(std::span<const std::byte> packet) noexcept {
  if (packet.size() < storage_packet_bytes ||
      storage_operation_of(packet) != storage_operation::complete)
    return std::nullopt;
  scsi_result out{.host_status = load_le32(&packet[status_at]),
                  .adapter = byte_at(packet, adapter_status_at),
                  .disk = byte_at(packet, disk_status_at),
                  .transferred = load_le32(&packet[transfer_at]),
                  .sense = std::nullopt};
  constexpr std::uint8_t sense_valid = 0x80;
  if (out.disk == check_condition && (out.adapter & sense_valid) != 0)
    out.sense = parse_sense(packet.subspan(
        command_at, std::min<std::size_t>(byte_at(packet, sense_length_at), sense_bytes_max)));
  return out;
}

// Success is only what says so throughout: a write called done on less may be lost.
scsi_verdict judge(const scsi_result& result) noexcept {
  constexpr std::uint8_t success = 0x01;
  if (result.adapter == success && result.disk == 0 && result.host_status == 0)
    return scsi_verdict::good;
  if (result.sense)
    return judge_sense(*result.sense);
  if (result.disk == disk_busy || result.disk == task_set_full)
    return scsi_verdict::busy;
  constexpr std::uint8_t status_mask = 0x3f;
  switch (result.adapter & status_mask) {
  case 0x05: // busy
    return scsi_verdict::busy;
  case 0x09: // timeout
  case 0x0b: // command timeout
    return scsi_verdict::timed_out;
  case 0x08: // no device
  case 0x0a: // selection timeout
  case 0x20: // invalid LUN
  case 0x21: // invalid target
    return scsi_verdict::gone;
  default:
    return scsi_verdict::failed;
  }
}

// --- commands ---------------------------------------------------------------------------

scsi_command scsi_read(std::uint64_t lba, std::uint32_t count, std::uint32_t bytes) noexcept {
  return transfer(0x28, 0x88, scsi_direction::read, lba, count, bytes);
}
scsi_command scsi_write(std::uint64_t lba, std::uint32_t count, std::uint32_t bytes,
                        bool forced) noexcept {
  scsi_command out = transfer(0x2a, 0x8a, scsi_direction::write, lba, count, bytes);
  if (forced)
    out.bytes[1] = std::byte{0x08};
  return out;
}
scsi_command scsi_synchronize_cache() noexcept {
  return command(0x35, 10, scsi_direction::none, 0);
}

scsi_command scsi_inquiry() noexcept {
  constexpr std::uint8_t standard_bytes = 36;
  scsi_command out = command(0x12, 6, scsi_direction::read, standard_bytes);
  out.bytes[4] = std::byte{standard_bytes};
  return out;
}
scsi_command scsi_read_capacity_10() noexcept { return command(0x25, 10, scsi_direction::read, 8); }
scsi_command scsi_read_capacity_16() noexcept {
  constexpr std::uint32_t capacity_bytes = 32;
  scsi_command out = command(0x9e, 16, scsi_direction::read, capacity_bytes);
  out.bytes[1] = std::byte{0x10};
  store_be32(&out.bytes[10], capacity_bytes);
  return out;
}
scsi_command scsi_mode_sense_caching() noexcept {
  scsi_command out = command(0x1a, 6, scsi_direction::read, scsi_answer_bytes);
  out.bytes[2] = std::byte{0x08};
  out.bytes[4] = std::byte{scsi_answer_bytes};
  return out;
}
scsi_command scsi_report_luns(std::uint32_t answer_bytes) noexcept {
  scsi_command out = command(0xa0, 12, scsi_direction::read, answer_bytes);
  store_be32(&out.bytes[6], answer_bytes);
  return out;
}

std::optional<scsi_device_kind> parse_inquiry(std::span<const std::byte> answer) noexcept {
  if (answer.empty())
    return std::nullopt;
  const std::uint8_t first = byte_at(answer, 0);
  if (first == 0)
    return scsi_device_kind::disk;
  // The top three bits say whether the unit is there, the others what it is.
  return first >> 5 != 0 || first == 0x1f ? scsi_device_kind::none : scsi_device_kind::other;
}

std::optional<scsi_capacity> parse_capacity_10(std::span<const std::byte> answer) noexcept {
  if (answer.size() < 8)
    return std::nullopt;
  const std::uint32_t last = load_be32(&answer[0]);
  auto out = capacity(last, load_be32(&answer[4]));
  if (out && last == 0xffff'ffff)
    out->blocks = 0;
  return out;
}
std::optional<scsi_capacity> parse_capacity_16(std::span<const std::byte> answer) noexcept {
  if (answer.size() < 12)
    return std::nullopt;
  return capacity(load_be64(&answer[0]), load_be32(&answer[8]));
}

// A header of four bytes, block descriptors, then the page asked for.
scsi_caching parse_mode_sense(std::span<const std::byte> answer) noexcept {
  scsi_caching out;
  if (answer.size() < 4)
    return out;
  const std::uint8_t of_device = byte_at(answer, 2);
  out.read_only = (of_device & 0x80) != 0;
  out.forced_writes = (of_device & 0x10) != 0;
  const std::size_t page = std::size_t{4} + byte_at(answer, 3);
  constexpr std::uint8_t write_cache_enabled = 0x04;
  if (page + 3 <= answer.size() && (byte_at(answer, page) & 0x7f) == 0x08)
    out.volatile_cache = (byte_at(answer, page + 2) & write_cache_enabled) != 0;
  return out;
}

std::optional<std::size_t> parse_report_luns(std::span<const std::byte> answer,
                                             std::span<std::uint8_t> out) noexcept {
  constexpr std::size_t entry_bytes = 8; // and as many before the first
  if (answer.size() < entry_bytes)
    return std::nullopt;
  const std::uint32_t listed = load_be32(&answer[0]); // in bytes, whatever of it came
  if (listed % entry_bytes != 0)
    return std::nullopt;
  const std::size_t entries = listed / entry_bytes;
  const std::size_t shown = std::min(entries, answer.size() / entry_bytes - 1);
  std::size_t found = 0;
  for (std::size_t i = 1; i <= shown; ++i) {
    const std::size_t at = i * entry_bytes;
    // One level, in peripheral or flat addressing, below 256: what a packet can name.
    const std::uint8_t method = byte_at(answer, at);
    if ((method != 0 && method != 0x40) || load_be32(&answer[at + 2]) != 0 ||
        load_be16(&answer[at + 6]) != 0)
      continue;
    if (found < out.size())
      out[found] = byte_at(answer, at + 1);
    ++found;
  }
  return found + (entries - shown);
}

} // namespace vtr::hyperv
