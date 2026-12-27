// The bodies of partition.hpp's parsers (parse_mbr, is_volume_boot_record,
// parse_gpt_header, parse_gpt_entry) and of read_table with its readers. Their
// declarations and contracts are in `../partition.hpp`, which includes this file at its
// end; included first, it includes partition.hpp, which then finishes this file's
// definitions.
#pragma once

#include <vtr/partition/partition.hpp> // IWYU pragma: keep

namespace vtr::partition {

constexpr std::expected<mbr, error> parse_mbr(std::span<const std::byte> s,
                                              std::uint64_t disk_blocks) noexcept {
  if (s.size() < 512)
    return std::unexpected(error::too_short);
  if (s[510] != std::byte{0x55} || s[511] != std::byte{0xaa})
    return std::unexpected(error::no_signature);
  mbr m;
  m.disk_signature = load_le32(s.data() + 440);
  for (std::size_t i = 0; i < 4; ++i)
    m.entries[i] = detail::entry_at(s, mbr_entry_offset + 16 * i);
  if (m.protective())
    return m;
  for (std::size_t i = 0; i < 4; ++i) {
    const mbr_entry& e = m.entries[i];
    if (!e.used())
      continue;
    if ((e.status != 0 && e.status != 0x80) || e.first == 0 ||
        std::uint64_t{e.first} + e.count > disk_blocks)
      return std::unexpected(error::bad_entry);
    for (std::size_t j = 0; j < i; ++j)
      if (m.entries[j].used() &&
          detail::overlap(e.first, e.count, m.entries[j].first, m.entries[j].count))
        return std::unexpected(error::bad_entry);
  }
  return m;
}

constexpr bool is_volume_boot_record(std::span<const std::byte> s) noexcept {
  if (s.size() < 512 || s[510] != std::byte{0x55} || s[511] != std::byte{0xaa})
    return false;
  const auto b = [&](std::size_t i) { return std::to_integer<std::uint8_t>(s[i]); };
  const auto named = [&](const char (&n)[9]) {
    for (int i = 0; i < 8; ++i)
      if (b(3 + i) != static_cast<std::uint8_t>(n[i]))
        return false;
    return true;
  };
  const bool jump = (b(0) == 0xeb && b(2) == 0x90) || b(0) == 0xe9;
  if (!jump)
    return false;
  if (named("EXFAT   ") || named("NTFS    "))
    return true;
  const std::uint32_t bps = load_le16(s.data() + 11);
  const std::uint32_t spc = b(13);
  const std::uint32_t reserved = load_le16(s.data() + 14);
  const std::uint32_t fats = b(16);
  const std::uint32_t media = b(21);
  return (bps == 512 || bps == 1024 || bps == 2048 || bps == 4096) && spc != 0 &&
         (spc & (spc - 1)) == 0 && reserved != 0 && fats != 0 && (media == 0xf0 || media >= 0xf8);
}

constexpr std::expected<gpt_header, error> parse_gpt_header(std::span<const std::byte> s,
                                                            std::uint64_t lba,
                                                            std::uint64_t disk_blocks) noexcept {
  if (s.size() < 92)
    return std::unexpected(error::too_short);
  constexpr char sig[8] = {'E', 'F', 'I', ' ', 'P', 'A', 'R', 'T'};
  for (int i = 0; i < 8; ++i)
    if (std::to_integer<char>(s[i]) != sig[i])
      return std::unexpected(error::no_signature);
  gpt_header h;
  h.revision = load_le32(s.data() + 8);
  h.header_size = load_le32(s.data() + 12);
  if ((h.revision >> 16) != 1)
    return std::unexpected(error::bad_revision);
  if (h.header_size < 92 || h.header_size > s.size())
    return std::unexpected(error::bad_size);
  // The CRC over header_size bytes with its own field zeroed.
  std::uint32_t c = crc32_update(crc32_init, s.first(16));
  constexpr std::byte zero[4]{};
  c = crc32_update(c, zero);
  c = crc32_final(crc32_update(c, s.subspan(20, h.header_size - 20)));
  if (c != load_le32(s.data() + 16))
    return std::unexpected(error::bad_crc);
  h.my_lba = load_le64(s.data() + 24);
  h.alternate_lba = load_le64(s.data() + 32);
  h.first_usable = load_le64(s.data() + 40);
  h.last_usable = load_le64(s.data() + 48);
  for (int i = 0; i < 16; ++i)
    h.disk_guid.bytes[i] = std::to_integer<std::uint8_t>(s[56 + i]);
  h.entries_lba = load_le64(s.data() + 72);
  h.entry_count = load_le32(s.data() + 80);
  h.entry_size = load_le32(s.data() + 84);
  h.entries_crc = load_le32(s.data() + 88);
  if (h.my_lba != lba || h.alternate_lba >= disk_blocks || h.alternate_lba == lba ||
      h.first_usable > h.last_usable || h.last_usable >= disk_blocks || h.first_usable < 2)
    return std::unexpected(error::bad_lba);
  // Neither header lies in the usable range, so no partition can cover one.
  if (detail::overlap(h.first_usable, h.last_usable - h.first_usable + 1, h.my_lba, 1) ||
      detail::overlap(h.first_usable, h.last_usable - h.first_usable + 1, h.alternate_lba, 1))
    return std::unexpected(error::bad_lba);
  if (h.entry_size < 128 || (h.entry_size & (h.entry_size - 1)) || h.entry_count == 0 ||
      h.entry_bytes() > max_entry_bytes)
    return std::unexpected(error::bad_size);
  return h;
}

constexpr gpt_entry parse_gpt_entry(std::span<const std::byte> s) noexcept {
  gpt_entry e;
  for (int i = 0; i < 16; ++i) {
    e.type.bytes[i] = std::to_integer<std::uint8_t>(s[i]);
    e.unique.bytes[i] = std::to_integer<std::uint8_t>(s[16 + i]);
  }
  e.first = load_le64(s.data() + 32);
  e.last = load_le64(s.data() + 40);
  e.attributes = load_le64(s.data() + 48);
  for (int i = 0; i < 36; ++i)
    e.name[i] = static_cast<char16_t>(load_le16(s.data() + 56 + 2 * i));
  return e;
}

} // namespace vtr::partition

namespace vtr::partition::detail {

// What one of a GPT's copies is by itself.
constexpr copy_state state_of(const std::expected<gpt_header, error>& read) noexcept {
  if (read)
    return copy_state::sound;
  return read.error() == error::io ? copy_state::unreadable : copy_state::damaged;
}

template <io::block_device D>
task<io::result<std::span<const std::byte>>> read_block(D& d, vtr::lease& scratch,
                                                        std::uint64_t lba) {
  scratch.clear();
  auto c = co_await d.read_blocks(lba, 1, std::move(scratch));
  scratch = std::move(c.buffer);
  if (!c.status)
    co_return std::unexpected(c.status.error());
  co_return std::span<const std::byte>(scratch.bytes());
}

template <std::size_t N, io::block_device D>
task<std::expected<gpt_header, error>> read_gpt(D& d, vtr::lease& scratch, std::uint64_t lba,
                                                table<N>& t, bool keep) {
  const io::block_geometry g = d.geometry();
  auto b = co_await read_block(d, scratch, lba);
  if (!b)
    co_return std::unexpected(error::io);
  auto h = parse_gpt_header(*b, lba, g.block_count);
  if (!h)
    co_return std::unexpected(h.error());
  // The entry array lies outside the usable range and inside the disk.
  const std::uint64_t array_blocks = (h->entry_bytes() + g.block_size - 1) / g.block_size;
  if (h->entries_lba < 2 || h->entries_lba >= g.block_count ||
      array_blocks > g.block_count - h->entries_lba ||
      overlap(h->entries_lba, array_blocks, h->first_usable,
              h->last_usable - h->first_usable + 1) ||
      overlap(h->entries_lba, array_blocks, lba, 1))
    co_return std::unexpected(error::bad_lba);
  std::uint32_t crc = crc32_init;
  std::uint64_t left = h->entry_bytes();
  std::size_t kept = 0, dropped = 0;
  std::array<std::uint64_t, 2> spans[N]{}; // [first, last] of kept entries, for overlaps
  std::uint16_t number = 0;                // of the entry: max_entry_bytes has 8192 of them
  // Overlap checks beyond the kept entries would need unbounded memory: entries past N
  // are checked against the kept ones only (README, "Known hazards").
  for (std::uint64_t k = 0; k < array_blocks; ++k) {
    auto blk = co_await read_block(d, scratch, h->entries_lba + k);
    if (!blk)
      co_return std::unexpected(error::io);
    const std::size_t take = left < blk->size() ? static_cast<std::size_t>(left) : blk->size();
    crc = crc32_update(crc, blk->first(take));
    left -= take;
    for (std::size_t off = 0; off + h->entry_size <= take; off += h->entry_size) {
      const gpt_entry e = parse_gpt_entry(blk->subspan(off, 128));
      ++number;
      if (!e.used())
        continue;
      if (e.first > e.last || e.first < h->first_usable || e.last > h->last_usable)
        co_return std::unexpected(error::bad_entry);
      for (std::size_t j = 0; j < kept; ++j)
        if (overlap(e.first, e.last - e.first + 1, spans[j][0], spans[j][1] - spans[j][0] + 1))
          co_return std::unexpected(error::bad_entry);
      if (kept == N) {
        ++dropped;
        continue;
      }
      spans[kept] = {e.first, e.last};
      if (keep) {
        partition_info& p = t.parts[kept];
        p = {};
        p.first = e.first;
        p.count = e.last - e.first + 1;
        p.number = number;
        p.type = e.type;
        p.unique = e.unique;
        p.attributes = e.attributes;
        p.name = e.name;
      }
      ++kept;
    }
    // An entry size above the block size: entries straddle blocks. Only 128-byte
    // multiples up to the block size are parsed (README); larger ones still count in
    // the CRC and the table is refused below.
  }
  if (crc32_final(crc) != h->entries_crc)
    co_return std::unexpected(error::bad_crc);
  if (h->entry_size > g.block_size)
    co_return std::unexpected(error::bad_size);
  if (keep) {
    t.count = kept;
    t.dropped = dropped;
  }
  co_return *h;
}

template <std::size_t N, io::block_device D>
task<std::expected<void, error>> read_logical(D& d, vtr::lease& scratch, const mbr_entry& ext,
                                              table<N>& t, std::uint16_t& number) {
  std::uint64_t ebr = ext.first;
  const std::uint64_t end = std::uint64_t{ext.first} + ext.count;
  for (unsigned links = 0;; ++links) {
    if (links == max_logical)
      co_return std::unexpected(error::loop);
    auto b = co_await read_block(d, scratch, ebr);
    if (!b)
      co_return std::unexpected(error::io);
    if (b->size() < 512 || (*b)[510] != std::byte{0x55} || (*b)[511] != std::byte{0xaa})
      co_return std::unexpected(error::no_signature);
    const mbr_entry part = entry_at(*b, mbr_entry_offset);
    const mbr_entry next = entry_at(*b, mbr_entry_offset + 16);
    if (part.used()) {
      // The logical partition is relative to its EBR, and lies after it, inside the
      // extended partition.
      const std::uint64_t first = ebr + part.first;
      if (part.first == 0 || first + part.count > end || (part.status != 0 && part.status != 0x80))
        co_return std::unexpected(error::bad_entry);
      for (std::size_t j = 0; j < t.count; ++j)
        if (overlap(first, part.count, t.parts[j].first, t.parts[j].count))
          co_return std::unexpected(error::bad_entry);
      if (t.count < N) {
        partition_info& p = t.parts[t.count++];
        p = {};
        p.first = first;
        p.count = part.count;
        p.mbr_type = part.type;
        p.bootable = part.status == 0x80;
        p.logical = true;
        p.number = number;
      } else {
        ++t.dropped;
      }
      ++number;
    }
    if (!next.used())
      co_return std::expected<void, error>{};
    // The next EBR is relative to the extended partition's start, inside it, after this
    // one (so the chain only moves forward and cannot loop).
    // It also lies past this link's logical partition: with the EBRs in order, no logical
    // partition then covers an EBR (a file system written there would rewrite the chain).
    const std::uint64_t at = std::uint64_t{ext.first} + next.first;
    if (!next.extended() || at <= ebr || at >= end ||
        (part.used() && at < ebr + part.first + part.count))
      co_return std::unexpected(error::bad_entry);
    ebr = at;
  }
}

} // namespace vtr::partition::detail

namespace vtr::partition {

template <std::size_t MaxPartitions, io::block_device D>
task<std::expected<table<MaxPartitions>, error>> read_table(D& d, vtr::lease& scratch) {
  table<MaxPartitions> t;
  const io::block_geometry g = d.geometry();
  auto b0 = co_await detail::read_block(d, scratch, 0);
  if (!b0)
    co_return std::unexpected(error::io);
  auto m = parse_mbr(*b0, g.block_count);
  if (!m) {
    // Unpartitioned: no signature, or a volume boot record whose boot code fills the
    // entries (a file system at LBA 0).
    if (m.error() == error::no_signature ||
        (m.error() == error::bad_entry && is_volume_boot_record(*b0)))
      co_return t;
    co_return std::unexpected(m.error());
  }
  if (!m->protective()) {
    t.disk_signature = m->disk_signature;
    if (m->empty())
      co_return t;
    t.k = kind::mbr;
    for (std::uint16_t number = 1; const mbr_entry& e : m->entries) {
      const std::uint16_t its_own = number++;
      if (!e.used() || e.extended())
        continue;
      if (t.count < MaxPartitions) {
        partition_info& p = t.parts[t.count++];
        p.number = its_own;
        p.first = e.first;
        p.count = e.count;
        p.mbr_type = e.type;
        p.bootable = e.status == 0x80;
      } else {
        ++t.dropped;
      }
    }
    std::uint16_t number = 5; // of the next one inside an extended partition
    for (const mbr_entry& e : m->entries)
      if (e.used() && e.extended())
        if (auto r = co_await detail::read_logical(d, scratch, e, t, number); !r)
          co_return std::unexpected(r.error());
    co_return t;
  }
  t.k = kind::gpt;
  auto primary = co_await detail::read_gpt(d, scratch, 1, t, true);
  t.primary = detail::state_of(primary);
  // The backup: where the primary says, or the last block.
  const std::uint64_t backup_lba = primary ? primary->alternate_lba : g.block_count - 1;
  auto backup = co_await detail::read_gpt(d, scratch, backup_lba, t, !primary);
  t.backup = detail::state_of(backup);
  if (backup &&
      (backup->alternate_lba != 1 || (primary && (backup->disk_guid != primary->disk_guid ||
                                                  backup->first_usable != primary->first_usable ||
                                                  backup->last_usable != primary->last_usable))))
    t.backup = copy_state::foreign;
  t.copies_differ =
      primary && backup &&
      !(t.backup == copy_state::sound && backup->entries_crc == primary->entries_crc &&
        backup->entry_count == primary->entry_count && backup->entry_size == primary->entry_size);
  if (!primary && t.backup != copy_state::sound)
    co_return std::unexpected(t.backup == copy_state::unreadable ? error::io : primary.error());
  t.disk_guid = primary ? primary->disk_guid : backup->disk_guid;
  co_return t;
}

} // namespace vtr::partition
