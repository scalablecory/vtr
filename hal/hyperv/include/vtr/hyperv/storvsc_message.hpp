// What a guest and the host's storage controller say to each other: packets on a VMBus
// channel, most of which carry one SCSI command or its result, and the few SCSI commands a
// disk needs. storvsc.hpp is the driver.
//
// The packets are not specified: decision 0203 names the sources and what each was read for.
// The commands are SPC's and SBC's (T10), big-endian; the packets are little-endian.
//
// The host is untrusted. The parsers take a private copy, check every length against it, and
// give values.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/hyperv/vmbus_message.hpp>

namespace vtr::hyperv {

// The device class of a SCSI controller's channel.
inline constexpr guid scsi_class = parse_guid("ba6163d9-04a1-4d29-b605-72e2ffb1dc7f");

// --- packets ------------------------------------------------------------------------------

enum class storage_operation : std::uint32_t {
  complete = 1,      // the host's answer to anything
  remove_device = 2, // the host's: a disk is gone
  execute = 3,       // a SCSI command
  begin_initialization = 7,
  end_initialization = 8,
  query_version = 9,
  query_properties = 10,
  enumerate_bus = 11, // the host's: disks came or went
};

// The protocol's versions this driver speaks, each named by the number it goes by. They have
// the same packets; earlier ones have shorter ones.
enum class storage_version : std::uint16_t {
  v5_1 = 0x0501, // Windows 8, Windows Server 2012
  v6_0 = 0x0600, // Windows 8.1, Windows Server 2012 R2
};
inline constexpr std::array storage_versions = {storage_version::v6_0, storage_version::v5_1};

inline constexpr std::size_t storage_packet_bytes = 0x40, sense_bytes_max = 0x14;
using storage_packet = std::array<std::byte, storage_packet_bytes>;

// Where a disk is on its controller. Other guests look at targets 0 and 1 only.
struct scsi_address {
  std::uint8_t target = 0, lun = 0;
  bool operator==(const scsi_address&) const = default;
};

// Which way a command's data goes: to the disk, from it, or there is none.
enum class scsi_direction : std::uint8_t { write = 0, read = 1, none = 2 };

// One SCSI command: its bytes, and the data that goes with it.
struct scsi_command {
  std::array<std::byte, 16> bytes{};
  std::uint8_t length = 0; // of `bytes`
  scsi_direction direction = scsi_direction::none;
  std::uint32_t transfer_bytes = 0;
};

// The packet of a set-up step; `word` is the version of query_version.
storage_packet write_storage_step(storage_operation operation, std::uint16_t word = 0) noexcept;
// The packet that has the host carry out `command`.
storage_packet write_storage_command(scsi_address address, const scsi_command& command) noexcept;

// The operation of a packet, 0 if it is too short to have one.
storage_operation storage_operation_of(std::span<const std::byte> packet) noexcept;

// The host's answer to a set-up step.
struct storage_reply {
  std::uint32_t status = 0; // an NTSTATUS: 0 is success
  std::uint16_t version = 0;
  std::uint32_t max_transfer_bytes = 0; // of query_properties
};
std::optional<storage_reply> parse_storage_reply(std::span<const std::byte> packet) noexcept;

// --- results ------------------------------------------------------------------------------

// What a disk said beyond "check condition": why.
struct scsi_sense {
  std::uint8_t key = 0, code = 0, qualifier = 0; // SPC's sense key, ASC and ASCQ
};

// How the host says a command ended.
struct scsi_result {
  std::uint32_t host_status = 0;   // an NTSTATUS
  std::uint8_t adapter = 0;        // Windows' SRB_STATUS: 1 is success, bits 6 and 7 are flags
  std::uint8_t disk = 0;           // SAM's status: 0 is good, 2 is check condition
  std::uint32_t transferred = 0;   // bytes; true only of a success
  std::optional<scsi_sense> sense; // of a check condition, if it came
};
// Nothing if the packet is no answer to a command.
std::optional<scsi_result> parse_scsi_result(std::span<const std::byte> packet) noexcept;

// What a result means for the command.
enum class scsi_verdict : std::uint8_t {
  good, // carried out, as far as `transferred` says
  // Not carried out, and the command may be sent again:
  attention, // the disk had something to say first
  reset,     // the same: it was powered on or reset, and may have lost its cache
  changed,   // the same: its size, or what else it reports of itself
  busy,      // it cannot take the command now
  // Not carried out, and not to be sent again:
  replaced,     // another disk or medium may be in its place
  gone,         // no such disk any more
  read_only,    // the disk is write-protected
  out_of_range, // past the disk's end
  refused,      // the disk does not know the command, or not this form of it
  // Unknown: all, part or none of it may have been carried out.
  timed_out, // the host gave up on it
  failed,
};
scsi_verdict judge(const scsi_result& result) noexcept;

// --- commands -----------------------------------------------------------------------------

// READ or WRITE of `count` blocks, `bytes` in all, in the 10-byte form where that can say it.
// `forced` is SBC's FUA: the data is on the medium when the command ends.
scsi_command scsi_read(std::uint64_t lba, std::uint32_t count, std::uint32_t bytes) noexcept;
scsi_command scsi_write(std::uint64_t lba, std::uint32_t count, std::uint32_t bytes,
                        bool forced) noexcept;
// SYNCHRONIZE CACHE of the whole disk, answered when it is done.
scsi_command scsi_synchronize_cache() noexcept;

// Questions about a disk. The answers to all but REPORT LUNS are at most scsi_answer_bytes.
inline constexpr std::uint32_t scsi_answer_bytes = 64;
scsi_command scsi_inquiry() noexcept;
scsi_command scsi_read_capacity_10() noexcept;
scsi_command scsi_read_capacity_16() noexcept;
scsi_command scsi_mode_sense_caching() noexcept;
scsi_command scsi_report_luns(std::uint32_t answer_bytes) noexcept;

// INQUIRY: what is at the address.
enum class scsi_device_kind : std::uint8_t { disk, other, none };
std::optional<scsi_device_kind> parse_inquiry(std::span<const std::byte> answer) noexcept;

// READ CAPACITY, either form. A 10-byte answer that says the disk is too large for it has
// `blocks` 0. Nothing if the size cannot be true.
struct scsi_capacity {
  std::uint64_t blocks = 0;
  std::uint32_t block_bytes = 0; // a power of two, 512 or more
};
std::optional<scsi_capacity> parse_capacity_10(std::span<const std::byte> answer) noexcept;
std::optional<scsi_capacity> parse_capacity_16(std::span<const std::byte> answer) noexcept;

// MODE SENSE(6) of the caching page. What the answer does not say is what is safe to assume:
// a cache that loses writes, and no FUA.
struct scsi_caching {
  bool read_only = false;
  bool forced_writes = false; // DPOFUA: the disk takes FUA
  bool volatile_cache = true; // WCE
};
scsi_caching parse_mode_sense(std::span<const std::byte> answer) noexcept;

// REPORT LUNS: writes the logical units that `scsi_address` can name to `out`, as many as fit,
// and returns how many there are. Nothing if the answer contradicts itself.
std::optional<std::size_t> parse_report_luns(std::span<const std::byte> answer,
                                             std::span<std::uint8_t> out) noexcept;

} // namespace vtr::hyperv
