// A virtual machine that writes on its disk when it was switched on. This is the program itself:
// it runs on the simulated host of hyperv_first.cpp, and in the image of hyperv_machine.cpp.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <vtr/core/endian.hpp>
#include <vtr/hyperv/guest.hpp>
#include <vtr/hyperv/storvsc.hpp>
#include <vtr/hyperv/time_sync.hpp>
#include <vtr/io/must.hpp>

// guide: diary
namespace hv = vtr::hyperv;

// Writes `now` into the disk's block 0, after the word "switched", and returns what was there.
// Nothing, and nothing written, for a disk without that word: it is somebody else's.
inline vtr::task<std::optional<std::int64_t>> note(hv::storvsc_disk& disk, std::int64_t now,
                                                   vtr::lease page) {
  auto read = co_await vtr::io::must(disk.read_blocks(0, 1, std::move(page)));
  std::byte* block = read.buffer.bytes().data();
  if (std::memcmp(block, "switched", 8) != 0)
    co_return std::nullopt;

  const auto before = static_cast<std::int64_t>(vtr::load_le64(block + 8));
  vtr::store_le64(block + 8, static_cast<std::uint64_t>(now));
  co_await vtr::io::must(disk.write_blocks(0, std::move(read.buffer)));
  co_await vtr::io::must(disk.flush()); // now a power cut cannot undo it
  co_return before;
}

using say_times = void (*)(std::int64_t now, std::int64_t before); // before: 0 for never

// Tells `say` when the machine was switched on, and when the time before: seconds since 1970, as
// the host believes them. Returns false for a disk that is somebody else's.
inline vtr::task<bool> write_diary(hv::guest& vm, hv::storvsc& controller, hv::scsi_address where,
                                   say_times say) {
  const hv::host_time time = co_await hv::read_host_time(vm);
  const std::int64_t now = time.unix_ns_at(vm.loop().now()) / 1'000'000'000;

  co_await controller.start(vm.first(hv::scsi_class));
  hv::storvsc_disk disk(controller, where);
  co_await disk.open(vm);
  const auto before = co_await note(disk, now, vm.pages(1));
  if (before)
    say(now, *before);
  co_return before.has_value();
}
// guide: end
