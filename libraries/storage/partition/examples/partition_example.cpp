// partition: builds a GPT disk image in memory (an EFI system partition and a data
// partition), damages its primary header, and reads the table back through the simulated
// block device: the backup header is used.
#include <cstdio>
#include <vtr/block/legacy.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/partition/build.hpp>
#include <vtr/partition/partition.hpp>

using namespace vtr;
namespace pt = vtr::partition;

namespace {
alignas(64) std::byte image[2048 * 512];
alignas(64) std::byte log_bytes[8 * 512];
alignas(64) std::byte scratch_mem[512];
using device = block::legacy::memory_device<2, 4>; // the old form until 13j's E9

task<void> list(device& d, lease& scratch, bool& ok) {
  auto t = co_await pt::read_table(d, scratch);
  if (!t)
    co_return;
  std::printf("GPT: primary header %s, backup %s; %zu partitions\n",
              t->primary_ok ? "valid" : "damaged", t->backup_ok ? "valid" : "damaged", t->count);
  for (const auto& p : t->partitions())
    std::printf("  blocks %llu-%llu%s\n", static_cast<unsigned long long>(p.first),
                static_cast<unsigned long long>(p.first + p.count - 1),
                p.type == pt::type_guid::efi_system ? " (EFI system)" : "");
  ok = t->count == 2 && !t->primary_ok && t->backup_ok;
}
} // namespace

int main() {
  const auto l = pt::layout_for(2048, 512);
  const pt::gpt_spec parts[] = {
      {pt::type_guid::efi_system, pt::guid::parse("01234567-89AB-CDEF-0123-456789ABCDEF"),
       l.first_usable, 1023, 0, "ESP"},
      {pt::type_guid::linux_data, pt::guid::parse("FEDCBA98-7654-3210-FEDC-BA9876543210"), 1024,
       l.last_usable, 0, "data"}};
  if (!pt::build_gpt(image, 512, pt::guid::parse("00000000-0000-0000-0000-0000000000AB"), parts))
    return 1;
  image[512 + 40] ^= std::byte{1}; // the primary header's CRC no longer matches
  device d({.block_size = 512, .volatile_cache = false}, image, {}, log_bytes);
  lease scratch = lease::borrow(scratch_mem);
  bool ok = false;
  start_detached(list(d, scratch, ok));
  while (d.poll()) {
  }
  return ok ? 0 : 1;
}
