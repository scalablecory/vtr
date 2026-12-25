// The bodies of fat::volume's create, rename and of what they use (locate, set_first_byte,
// second_entry, and delete_entry, which is remove()'s too). Their declarations and contracts
// are in `../fat.hpp`, which includes this file at its end; included first, it includes fat.hpp,
// which then finishes this file's definitions.
#pragma once

#include <vtr/fat/fat.hpp> // IWYU pragma: keep

namespace vtr::fat {

template <io::block_device D, std::size_t CacheSectors>
volume<D, CacheSectors>::second_entry::~second_entry() {
  if (of == nullptr)
    return;
  const auto& slots = entry.slots;
  const std::uint64_t lba = slots[entry.slot_count - 1].lba;
  // It counts in the cache alone as long as its sector waits to be written.
  bool waits = false;
  for (const cache_entry& e : of->cache_)
    waits = waits || (e.valid && e.dirty && !e.unflushed && e.lba == lba);
  if (tried || (counts && !waits)) {
    of->require_repair();
    return;
  }
  for (std::uint8_t i = 0; i < entry.slot_count; ++i)
    if (std::byte* s = of->fast(slots[i].lba, kind::dir, access::write))
      s[slots[i].offset] = std::byte{0xe5};
}

template <io::block_device D, std::size_t CacheSectors>
task<result<entry_info>> volume<D, CacheSectors>::locate(std::string_view path, file& dir,
                                                         std::string_view& leaf) {
  if (auto r = co_await walk_to_parent(path, dir, leaf); !r)
    co_return std::unexpected(r.error());
  if (leaf.empty())
    co_return std::unexpected(error::invalid_argument); // the root
  co_return co_await find(dir, leaf);
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::set_first_byte(slot_pos at, std::byte value) {
  auto s = co_await sector(at.lba, kind::dir, access::write);
  if (!s)
    co_return std::unexpected(s.error());
  (*s)[at.offset] = value;
  co_return result<void>{};
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::delete_entry(const entry_info& entry) {
  // Its long name's parts come into the cache first, so that nothing can fail once it is gone.
  const std::uint8_t last = entry.slot_count - 1;
  for (std::uint8_t i = 0; i < last; ++i)
    if (fast(entry.slots[i].lba, kind::dir, access::read) == nullptr)
      if (auto r = co_await load(entry.slots[i].lba, kind::dir); !r)
        co_return r;
  if (auto r = co_await set_first_byte(entry.slots[last], std::byte{0xe5}); !r)
    co_return r;
  // The parts follow however the sync ends, a refused frame included: nobody finds them again,
  // now that the entry is gone in the cache.
  struct rest {
    volume* of;
    const entry_info& entry;
    ~rest() {
      for (std::uint8_t i = 0; i + 1 < entry.slot_count; ++i)
        if (std::byte* s = of->fast(entry.slots[i].lba, kind::dir, access::write))
          s[entry.slots[i].offset] = std::byte{0xe5};
    }
  } const parts{this, entry};
  co_return co_await sync();
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::create(std::string_view path) {
  if (auto w = may_write(); !w)
    co_return w;
  file dir;
  std::string_view leaf;
  const auto there = co_await locate(path, dir, leaf);
  if (there)
    co_return std::unexpected(error::exists);
  if (there.error() != error::not_found || leaf.empty()) // empty: no such directory
    co_return std::unexpected(there.error());
  const auto made = co_await create_entry(dir, leaf, attr::archive, 0, true);
  if (!made)
    co_return std::unexpected(made.error());
  // As in rename(): complete on the disk while it does not count, and then its first byte.
  second_entry unfinished{this, *made};
  const slot_pos at = made->slots[made->slot_count - 1];
  std::byte* const entry = fast(at.lba, kind::dir, access::write) + at.offset;
  const std::byte first = entry[0];
  entry[0] = std::byte{0xe5};
  if (auto r = co_await sync(); !r)
    co_return r;
  if (auto r = co_await set_first_byte(at, first); !r)
    co_return r;
  unfinished.of = nullptr;
  co_return result<void>{};
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::rename(std::string_view from, std::string_view to) {
  if (auto w = may_write(); !w)
    co_return w;
  file from_dir, to_dir;
  std::string_view leaf;
  auto old = co_await locate(from, from_dir, leaf);
  if (!old)
    co_return std::unexpected(old.error());
  const slot_pos old_at = old->slots[old->slot_count - 1];
  auto there = co_await locate(to, to_dir, leaf);
  if (!there && (there.error() != error::not_found || leaf.empty())) // empty: no such directory
    co_return std::unexpected(there.error());
  // Its ".." names the directory it is in, and could be torn while it changes.
  if (old->is_dir() && to_dir.first_cluster != from_dir.first_cluster)
    co_return std::unexpected(error::unsupported);
  if (there) {
    const slot_pos at = there->slots[there->slot_count - 1];
    if (at.lba != old_at.lba || at.offset != old_at.offset)
      co_return std::unexpected(error::exists);
    if (old->name_view() == leaf)
      co_return result<void>{};
  }

  // The new entry is made complete in a slot that is still deleted, with the times, the cluster
  // and the size of the old one. Then its first byte, which a torn write leaves old or new,
  // makes it count, and then the old one's makes that one deleted. Each step is synced.
  std::array<std::byte, 32> was;
  {
    auto s = co_await sector(old_at.lba, kind::dir, access::read);
    if (!s)
      co_return std::unexpected(s.error());
    std::memcpy(was.data(), *s + old_at.offset, was.size());
  }
  auto made = co_await create_entry(to_dir, leaf, old->attributes, 0, true);
  if (!made)
    co_return std::unexpected(made.error());
  second_entry second{this, *made};
  const slot_pos new_at = made->slots[made->slot_count - 1];
  std::byte* const entry = fast(new_at.lba, kind::dir, access::write) + new_at.offset;
  const std::byte first = entry[0];
  entry[0] = std::byte{0xe5};
  std::memcpy(entry + 13, was.data() + 13, was.size() - 13); // behind the name and its flags

  for (const bool counts : {false, true}) {
    if (counts) {
      if (auto r = co_await set_first_byte(new_at, first); !r)
        co_return r;
      second.counts = true;
    }
    auto r = co_await sync();
    second.tried = counts;
    if (!r)
      co_return r;
  }

  if (auto r = co_await delete_entry(*old); !r)
    co_return r;
  second.of = nullptr;
  co_return result<void>{};
}

} // namespace vtr::fat
