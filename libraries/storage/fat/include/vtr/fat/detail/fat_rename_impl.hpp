// The bodies of fat::volume's create, rename and of what they use (locate, set_first_byte,
// second_entry, and delete_entry, which is remove()'s too). Their declarations and contracts
// are in `../fat.hpp`, which includes this file at its end; included first, it includes fat.hpp,
// which then finishes this file's definitions.
#pragma once

#include <vtr/fat/fat.hpp> // IWYU pragma: keep

namespace vtr::fat {

template <io::block_device D, std::size_t CacheSectors, class Letters>
volume<D, CacheSectors, Letters>::second_entry::~second_entry() {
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

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<void>> volume<D, CacheSectors, Letters>::locate(std::string_view path, file& dir,
                                                            wanted& what, entry_record& out) {
  dir = root();
  what.name = {};
  if (dev_ == nullptr) // the cache may still have what an earlier mount read
    co_return std::unexpected(error::invalid_argument);
  for (std::size_t at = 0;;) {
    at = path.find_first_not_of('/', at);
    if (at == std::string_view::npos)
      co_return result<void>{};
    const std::string_view part = path.substr(at, path.find('/', at) - at);
    at = path.find_first_not_of('/', at + part.size());
    what.name = part;
    auto r = co_await find(dir, what, out);
    if (at == std::string_view::npos) // the last one
      co_return r;
    if (r && !out.is_dir())
      r = std::unexpected(error::not_dir);
    if (!r) {
      what.name = {};
      co_return r;
    }
    dir = to_file(out);
  }
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<void>> volume<D, CacheSectors, Letters>::set_first_byte(slot_pos at, std::byte value) {
  auto s = co_await sector(at.lba, kind::dir, access::write);
  if (!s)
    co_return std::unexpected(s.error());
  (*s)[at.offset] = value;
  co_return result<void>{};
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<void>> volume<D, CacheSectors, Letters>::delete_entry(const entry_record& entry) {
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
    const entry_record& entry;
    ~rest() {
      for (std::uint8_t i = 0; i + 1 < entry.slot_count; ++i)
        if (std::byte* s = of->fast(entry.slots[i].lba, kind::dir, access::write))
          s[entry.slots[i].offset] = std::byte{0xe5};
    }
  } const parts{this, entry};
  co_return co_await sync();
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<void>> volume<D, CacheSectors, Letters>::create(std::string_view path) {
  if (auto w = may_write(); !w)
    co_return w;
  file dir;
  entry_record made;
  wanted what;
  if (const auto there = co_await locate(path, dir, what, made); there)
    co_return std::unexpected(what.name.empty() ? error::invalid_argument : error::exists);
  else if (there.error() != error::not_found || what.name.empty()) // empty: no such directory
    co_return there;
  if (auto r = co_await create_entry(dir, what.name, attr::archive, 0, made, true); !r)
    co_return r;
  co_return co_await finish_entry(made);
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<void>> volume<D, CacheSectors, Letters>::finish_entry(const entry_record& made) {
  // As in rename(): complete on the disk while it does not count, and then its first byte.
  second_entry unfinished{this, made};
  const slot_pos at = made.where();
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

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<void>> volume<D, CacheSectors, Letters>::rename(std::string_view from,
                                                            std::string_view to) {
  if (auto w = may_write(); !w)
    co_return w;
  file from_dir, to_dir;
  entry_record old, made; // `made` is first what has the new name already
  wanted what;
  if (auto r = co_await locate(from, from_dir, what, old); !r)
    co_return r;
  if (what.name.empty())
    co_return std::unexpected(error::invalid_argument); // the root
  const slot_pos old_at = old.where();
  const auto there = co_await locate(to, to_dir, what, made);
  if (!there && (there.error() != error::not_found || what.name.empty())) // no such directory
    co_return there;
  if (what.name.empty())
    co_return std::unexpected(error::invalid_argument);
  // Its ".." names the directory it is in, and could be torn while it changes.
  if (old.is_dir() && to_dir.first_cluster != from_dir.first_cluster)
    co_return std::unexpected(error::unsupported);
  if (there) {
    const slot_pos at = made.where();
    if (at.lba != old_at.lba || at.offset != old_at.offset)
      co_return std::unexpected(error::exists);
    if (what.exact)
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
  if (auto r = co_await create_entry(to_dir, what.name, old.attributes, 0, made, true); !r)
    co_return r;
  second_entry second{this, made};
  const slot_pos new_at = made.where();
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

  if (auto r = co_await delete_entry(old); !r)
    co_return r;
  second.of = nullptr;
  co_return result<void>{};
}

} // namespace vtr::fat
