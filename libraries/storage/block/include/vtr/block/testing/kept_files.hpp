// Whether a file system's repair kept the files that the damage before it did not touch.
//
// A test makes a volume and, for each of its files, a kept_file: which bytes of the image
// the file rests on. It damages a copy of the image in any way, repairs that, lists what the
// volume then holds (found_file), and asks lost_file(). What the damage touched is not
// recorded while it is done: a file is touched when a byte it rests on differs between the two
// images, so no way of making damage can forget to say so.
//
// What a file rests on is for the file system's test to say: its directory entry, its links
// in the allocation tables, the same of every directory above it, and the system structures
// without which nothing is found. Its data is not among them: a repair that writes into a
// file's data has lost it, whoever's fault that is. Nor is another file's entry, with one
// exception: an earlier entry of the same directory that became the end mark hides all that
// follow, and no repair can know that they are there (`before`).
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <string>
#include <vector>

namespace vtr::block::testing {

// Ends the process: the sound volume cannot be made, or an operation did not end.
inline void must(bool held) {
  if (!held)
    std::abort();
}

// Bytes that no other seed gives.
inline std::vector<std::byte> contents(std::uint32_t seed, std::size_t size) {
  std::vector<std::byte> out(size);
  std::uint32_t x = seed * 2654435761u + 1;
  for (std::byte& b : out) {
    x = x * 1664525u + 1013904223u;
    b = static_cast<std::byte>(x >> 24);
  }
  return out;
}

// Bytes of an image, `mask` the bits of each that count.
struct image_part {
  std::size_t at = 0, size = 0;
  std::byte mask{0xff};
};

// What an entry says of its file's data. Two entries that say the same are one file under two
// names, and a repair may delete either.
struct file_claim {
  std::uint64_t first = 0, size = 0, written = 0;
  bool contiguous = false;
  bool operator==(const file_claim&) const = default;
};

// A file of the sound volume.
struct kept_file {
  std::string path;             // for the report
  std::size_t entry = 0;        // its entry's place in the image, which names it
  file_claim claim;             // as its entry has it
  std::vector<std::byte> bytes; // its data; what was written of it, when the size is more
  std::vector<image_part> rests_on;
  std::vector<std::size_t> before; // entries read before it, here and in the directories above
};

// A file that the volume lists after the repair.
struct found_file {
  std::size_t entry = 0;
  file_claim damaged; // what this entry said before the repair
  std::vector<std::byte> bytes;
};

inline bool touched(const kept_file& file, std::span<const std::byte> sound,
                    std::span<const std::byte> damaged) {
  for (const image_part& part : file.rests_on)
    for (std::size_t i = part.at; i < part.at + part.size; ++i)
      if (((sound[i] ^ damaged[i]) & part.mask) != std::byte{0})
        return true;
  return std::ranges::any_of(file.before, [&](std::size_t at) {
    return damaged[at] == std::byte{0} && sound[at] != std::byte{0};
  });
}

// The first of `files` that the damage did not touch and the repaired volume does not hold
// byte for byte; nullptr when it holds them all. One not under its own entry any more has to
// be under an entry that made the same claim. A file whose size is more than what was written
// to it may have lost some of the rest, which holds nothing.
inline const kept_file* lost_file(std::span<const kept_file> files,
                                  std::span<const std::byte> sound,
                                  std::span<const std::byte> damaged,
                                  std::span<const found_file> found) {
  for (const kept_file& file : files) {
    const auto holds = [&](const found_file& f) {
      if (f.entry != file.entry && f.damaged != file.claim)
        return false;
      const std::size_t written = file.bytes.size();
      if (file.claim.size == file.claim.written ? f.bytes.size() != written
                                                : f.bytes.size() < written)
        return false;
      return std::equal(file.bytes.begin(), file.bytes.end(), f.bytes.begin());
    };
    if (!std::ranges::any_of(found, holds) && !touched(file, sound, damaged))
      return &file;
  }
  return nullptr;
}

} // namespace vtr::block::testing
