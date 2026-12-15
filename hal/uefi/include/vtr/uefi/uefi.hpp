// The few UEFI definitions vtr uses (UEFI 2.10). Function pointers use the firmware's
// calling convention: Microsoft x64 on x86-64, the standard AAPCS64 on AArch64 (UEFI
// 2.10 2.3.6).
#pragma once

#include <cstdint>

namespace vtr::uefi {

#if defined(__x86_64__)
#define VTR_EFIAPI __attribute__((ms_abi))
#else
#define VTR_EFIAPI
#endif
using status = std::uint64_t;
inline constexpr status success = 0;
inline constexpr status error_bit = 1ull << 63;
inline constexpr status buffer_too_small = error_bit | 5;
inline constexpr status invalid_parameter = error_bit | 2;

struct guid {
  std::uint32_t d1;
  std::uint16_t d2, d3;
  std::uint8_t d4[8];
};
inline bool operator==(const guid& a, const guid& b) noexcept {
  if (a.d1 != b.d1 || a.d2 != b.d2 || a.d3 != b.d3)
    return false;
  for (int i = 0; i < 8; ++i)
    if (a.d4[i] != b.d4[i])
      return false;
  return true;
}
inline constexpr guid acpi20_table = {
    0x8868e871, 0xe4f1, 0x11d3, {0xbc, 0x22, 0x00, 0x80, 0xc7, 0x3c, 0x88, 0x81}};

struct table_header {
  std::uint64_t signature;
  std::uint32_t revision, header_size, crc32, reserved;
};

struct memory_descriptor {
  std::uint32_t type;
  std::uint64_t physical_start;
  std::uint64_t virtual_start;
  std::uint64_t pages;
  std::uint64_t attribute;
};
enum memory_type : std::uint32_t { // UEFI 2.10 7.2, EFI_MEMORY_TYPE
  reserved = 0,
  loader_code = 1,
  loader_data = 2,
  boot_services_code = 3,
  boot_services_data = 4,
  runtime_services_code = 5,
  runtime_services_data = 6,
  conventional = 7,
  unusable = 8, // errors detected in it
  acpi_reclaim = 9,
  acpi_nvs = 10,
  memory_mapped_io = 11,
  memory_mapped_io_port_space = 12,
  pal_code = 13,
  persistent = 14, // non-volatile (NVDIMM): not RAM to run on
  unaccepted = 15, // must be accepted (confidential VMs) before use
  max_type = 15
};

struct boot_services {
  table_header hdr;
  void* fn[44];
  // Indices into fn (UEFI spec order after the header).
  static constexpr int allocate_pages_i = 2, get_memory_map_i = 4, allocate_pool_i = 5,
                       free_pool_i = 6, handle_protocol_i = 16, exit_boot_services_i = 26,
                       stall_i = 28, locate_handle_buffer_i = 36;
  // EFI_ALLOCATE_TYPE and EFI_LOCATE_SEARCH_TYPE values used.
  static constexpr std::uint32_t allocate_address = 2, by_protocol = 2;

  // `out_address` holds the address asked for (allocate_address) and receives the one
  // given.
  status allocate_pages(std::uint32_t type, memory_type memory, std::uint64_t pages,
                        std::uint64_t* out_address) {
    using f = status VTR_EFIAPI (*)(std::uint32_t, std::uint32_t, std::uint64_t, std::uint64_t*);
    return reinterpret_cast<f>(fn[allocate_pages_i])(type, memory, pages, out_address);
  }
  status handle_protocol(void* handle, const guid* protocol, void** out) {
    using f = status VTR_EFIAPI (*)(void*, const guid*, void**);
    return reinterpret_cast<f>(fn[handle_protocol_i])(handle, protocol, out);
  }
  // The handles with `protocol`, in a pool buffer the caller frees.
  status locate_handle_buffer(std::uint32_t search, const guid* protocol, std::uint64_t* out_count,
                              void*** out_handles) {
    using f = status VTR_EFIAPI (*)(std::uint32_t, const guid*, void*, std::uint64_t*, void***);
    return reinterpret_cast<f>(fn[locate_handle_buffer_i])(search, protocol, nullptr, out_count,
                                                           out_handles);
  }

  status allocate_pool(memory_type type, std::uint64_t size, void** out) {
    using f = status VTR_EFIAPI (*)(std::uint32_t, std::uint64_t, void**);
    return reinterpret_cast<f>(fn[allocate_pool_i])(type, size, out);
  }
  status free_pool(void* p) {
    using f = status VTR_EFIAPI (*)(void*);
    return reinterpret_cast<f>(fn[free_pool_i])(p);
  }

  status get_memory_map(std::uint64_t* size, memory_descriptor* map, std::uint64_t* key,
                        std::uint64_t* desc_size, std::uint32_t* desc_version) {
    using f = status VTR_EFIAPI (*)(std::uint64_t*, memory_descriptor*, std::uint64_t*,
                                    std::uint64_t*, std::uint32_t*);
    return reinterpret_cast<f>(fn[get_memory_map_i])(size, map, key, desc_size, desc_version);
  }
  status exit_boot_services(void* image, std::uint64_t key) {
    using f = status VTR_EFIAPI (*)(void*, std::uint64_t);
    return reinterpret_cast<f>(fn[exit_boot_services_i])(image, key);
  }
  status stall(std::uint64_t microseconds) {
    using f = status VTR_EFIAPI (*)(std::uint64_t);
    return reinterpret_cast<f>(fn[stall_i])(microseconds);
  }
};

struct runtime_services {
  table_header hdr;
  void* fn[14];
  static constexpr int reset_system_i = 10;
  enum reset_type : std::uint32_t { cold = 0, warm = 1, shutdown = 2 };
  [[noreturn]] void reset_system(reset_type t) {
    using f = void VTR_EFIAPI (*)(std::uint32_t, status, std::uint64_t, void*);
    reinterpret_cast<f>(fn[reset_system_i])(t, success, 0, nullptr);
    __builtin_unreachable();
  }
};

struct configuration_table {
  guid vendor;
  void* table;
};

// EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL (UEFI 2.10 12.4), the members used here.
struct simple_text_output {
  void* reset;
  status(VTR_EFIAPI* output_string)(simple_text_output* self, const char16_t* text);
};

struct system_table {
  table_header hdr;
  char16_t* firmware_vendor;
  std::uint32_t firmware_revision;
  void* console_in_handle;
  void* con_in;
  void* console_out_handle;
  simple_text_output* con_out;
  void* standard_error_handle;
  void* std_err;
  runtime_services* runtime;
  boot_services* boot;
  std::uint64_t table_entries;
  configuration_table* configuration;
};

// The ACPI 2.0+ RSDP from the configuration tables; 0 if the firmware publishes none.
inline std::uint64_t find_rsdp(const system_table& st) noexcept {
  std::uint64_t rsdp = 0;
  for (std::uint64_t i = 0; i < st.table_entries; ++i)
    if (st.configuration[i].vendor == acpi20_table)
      rsdp = reinterpret_cast<std::uint64_t>(st.configuration[i].table);
  return rsdp;
}

// EFI_DTB_TABLE_GUID (UEFI 2.10 4.6.1.2): the flattened device tree a firmware for Arm
// publishes (AAVMF does when the machine has no ACPI tables).
inline constexpr guid dtb_table = {
    0xb1b621d5, 0xf19c, 0x41a5, {0x83, 0x0b, 0xd9, 0x15, 0x2c, 0x69, 0xaa, 0xe0}};
// The device tree from the configuration tables; 0 if the firmware publishes none.
inline std::uint64_t find_dtb(const system_table& st) noexcept {
  for (std::uint64_t i = 0; i < st.table_entries; ++i)
    if (st.configuration[i].vendor == dtb_table)
      return reinterpret_cast<std::uint64_t>(st.configuration[i].table);
  return 0;
}

} // namespace vtr::uefi
