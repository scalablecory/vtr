// take_computer.hpp against a scripted firmware: its table, as a program gets it.
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>
#include <vtr/testing/testing.hpp>
#include <vtr/uefi/take_computer.hpp>

namespace {

namespace uefi = vtr::uefi;
using uefi::status;

struct firmware {
  uefi::boot_services boot{};
  uefi::system_table table{};
  std::vector<std::unique_ptr<std::byte[]>> pool;
  std::uint64_t free_pages = 256;
  int refusals = 0; // so many ExitBootServices fail
  bool no_memory = false;
  int image = 0;
  void* left_by = nullptr;
  std::uint32_t pool_type = 0;

  firmware();
};
firmware* now = nullptr;

status VTR_EFIAPI get_memory_map(std::uint64_t* size, uefi::memory_descriptor* map,
                                 std::uint64_t* key, std::uint64_t* each, std::uint32_t* version) {
  const std::uint64_t room = *size;
  *size = *each = sizeof(uefi::memory_descriptor);
  *version = 1;
  *key = 7;
  if (map == nullptr || room < *size)
    return uefi::buffer_too_small;
  *map = {uefi::conventional, 0x100000, 0, now->free_pages, 0};
  return uefi::success;
}
status VTR_EFIAPI allocate_pool(std::uint32_t type, std::uint64_t size, void** out) {
  if (now->no_memory)
    return uefi::error_bit | 9;
  now->pool_type = type;
  now->pool.emplace_back(new std::byte[size]);
  *out = now->pool.back().get();
  return uefi::success;
}
status VTR_EFIAPI exit_boot(void* image, std::uint64_t key) {
  if (key != 7 || now->refusals-- > 0)
    return uefi::invalid_parameter;
  now->left_by = image;
  return uefi::success;
}
firmware::firmware() {
  now = this;
  boot.fn[uefi::boot_services::get_memory_map_i] = reinterpret_cast<void*>(&get_memory_map);
  boot.fn[uefi::boot_services::allocate_pool_i] = reinterpret_cast<void*>(&allocate_pool);
  boot.fn[uefi::boot_services::exit_boot_services_i] = reinterpret_cast<void*>(&exit_boot);
  table.boot = &boot;
}

} // namespace

TEST_CASE("take_computer: the firmware goes, and the memory map is the program's") {
  firmware fw;
  fw.refusals = 2;
  const auto taken = uefi::take_computer(fw.table, &fw.image);
  REQUIRE(taken.has_value());
  CHECK(fw.left_by == &fw.image);
  CHECK_EQ(fw.pool_type, std::uint32_t{uefi::loader_data});
  const auto memory = uefi::validate(taken->memory);
  REQUIRE(memory.has_value());
  CHECK_EQ(memory->conventional_bytes, std::uint64_t{256 * 4096});
}

TEST_CASE("take_computer: a firmware that stays is an error with its reason") {
  firmware fw;
  fw.refusals = 1000;
  const auto kept = uefi::take_computer(fw.table, &fw.image);
  REQUIRE(!kept.has_value());
  CHECK_EQ(std::string(describe(kept.error())), "ExitBootServices failed");
  fw.no_memory = true;
  const auto full = uefi::take_computer(fw.table, &fw.image);
  REQUIRE(!full.has_value());
  CHECK_EQ(std::string(describe(full.error())), "AllocatePool for the memory map failed");
}
