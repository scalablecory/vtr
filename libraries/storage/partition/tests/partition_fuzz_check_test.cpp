// The check of partition_disk_fuzz finds what is wrong when the calls are: each fault is planted.
#include "../fuzz/disk_check.hpp"

#include <string>
#include <vector>
#include <vtr/block/read_write.hpp>
#include <vtr/testing/testing.hpp>

using disk_check::real_calls;
using input = std::vector<std::uint8_t>;

namespace {

template <class Calls = real_calls>
std::string says(const input& bytes) {
  const char* const wrong = disk_check::wrong_with<Calls>(bytes);
  return wrong == nullptr ? "" : wrong;
}

const input blank = {0}, made = {1};
const input photo = {0, 4, 9, 0, 'p'};           // in the partition, on a blank disk
const input flaky_photo = {4, 4, 9, 0, 'p'};     // the same, and the first request fails
const input damaged = {1, 2, 60, 0, 0x77};       // in the header of the first copy
const input unreadable = {1, 0x82, 0, 0, 0};     // the same header
const input no_table = {1, 0, 0xfe, 0x01, 0x00}; // half of block 0's 55AAh is gone

// Erases without a look.
struct erases : real_calls {
  static vtr::task<void> make(vtr::block::simulated_disk& disk, vtr::random::entropy_ref chance) {
    return vtr::partition::erase_whole_disk(disk, disk_check::parts, chance);
  }
};
// Does nothing and says that all is well.
struct idle : real_calls {
  static vtr::task<void> make(vtr::block::simulated_disk&, vtr::random::entropy_ref) { co_return; }
  static vtr::task<vtr::partition::repaired> repair(vtr::block::simulated_disk&) {
    co_return vtr::partition::repaired::nothing;
  }
};
vtr::task<void> spoil(vtr::block::simulated_disk& disk, std::uint64_t block) {
  const std::vector<std::byte> one(disk_check::block, std::byte{0x21});
  co_await vtr::block::write(disk, block, one);
}
// Writes to block 1 and then refuses.
struct writes_and_refuses : real_calls {
  static vtr::task<void> make(vtr::block::simulated_disk& disk, vtr::random::entropy_ref) {
    co_await spoil(disk, 1);
    vtr::raise<vtr::state_conflict>(vtr::errc::exists);
  }
};
// Takes a disk that it cannot read for one that may be written over.
struct takes_failure_for_blank : real_calls {
  static vtr::task<void> make(vtr::block::simulated_disk& disk, vtr::random::entropy_ref) {
    std::vector<std::byte> first(disk_check::block);
    bool can_read = true;
    try {
      co_await vtr::block::read(disk, 0, first);
    } catch (const vtr::io_failure&) {
      can_read = false;
    }
    if (!can_read)
      co_await spoil(disk, 1);
    vtr::raise<vtr::state_conflict>(vtr::errc::exists);
  }
};
template <std::uint64_t Block, bool Refuses>
struct repairs_badly : real_calls {
  static vtr::task<vtr::partition::repaired> repair(vtr::block::simulated_disk& disk) {
    co_await spoil(disk, Block);
    if (Refuses)
      vtr::raise<vtr::malformed_data>(vtr::errc::malformed);
    co_return vtr::partition::repaired::nothing;
  }
};
using refuses_after = repairs_badly<1, true>;
using repairs_block_0 = repairs_badly<0, false>;
using repairs_a_partition = repairs_badly<2048, false>;

} // namespace

TEST_CASE("disk_check: the calls as they are pass, on each kind of disk") {
  for (const input& one : {blank, made, photo, flaky_photo, damaged, unreadable, no_table, input{2},
                           input{3}, input{2, 4, 9, 0, 'p'}, input{3, 4, 9, 0, 'p'}})
    CHECK_EQ(says(one), std::string());
}

TEST_CASE("disk_check: a call that loses, writes or claims what it should not is found") {
  CHECK_EQ(says<erases>(photo), std::string("make_table wrote over somebody's bytes"));
  CHECK_EQ(says<erases>(blank), std::string());
  CHECK_EQ(says<idle>(blank), std::string("make_table returned, and its table is not there"));
  CHECK_EQ(says<idle>(damaged), std::string("repair returned, and the copies are not both sound"));
  CHECK_EQ(says<writes_and_refuses>(blank),
           std::string("make_table refused a disk and wrote to it"));
  CHECK_EQ(says<takes_failure_for_blank>(photo), std::string());
  CHECK_EQ(says<takes_failure_for_blank>(flaky_photo),
           std::string("make_table wrote to a disk after a failed read, which it refuses without "
                       "one"));
  CHECK_EQ(says<refuses_after>(made), std::string("repair refused a disk and wrote to it"));
  CHECK_EQ(says<repairs_block_0>(made), std::string("repair wrote to block 0 or to a partition"));
  CHECK_EQ(says<repairs_a_partition>(made),
           std::string("repair wrote to block 0 or to a partition"));
}
