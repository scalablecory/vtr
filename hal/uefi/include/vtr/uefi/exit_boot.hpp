// Leaving the UEFI boot services (UEFI 2.10 7.4), separated from the firmware calls so the
// retry rules are tested on the host. Header only.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/uefi/uefi.hpp>

namespace vtr::uefi {

// ExitBootServices attempts before giving up (the map key changes whenever the firmware
// allocates, so a few are normal).
inline constexpr unsigned exit_boot_attempts = 8;
// Descriptors of room allocated beyond the size GetMemoryMap reports. After a failed
// ExitBootServices only GetMemoryMap and ExitBootServices may be called (UEFI 2.10 7.4,
// EFI_BOOT_SERVICES.ExitBootServices()), so the buffer cannot be replaced then: the slack
// covers the descriptors the firmware adds meanwhile.
inline constexpr unsigned exit_boot_slack_descriptors = 32;
// Buffers allocated for the map before giving up: each is the reported size plus the slack,
// so a firmware that still answers BUFFER_TOO_SMALL after this many is not converging.
inline constexpr unsigned exit_boot_allocations = 8;

struct exit_boot_result {
  const std::byte* map = nullptr; // the final memory map (nullptr on failure)
  std::uint64_t size = 0, desc_size = 0;
  unsigned allocations = 0;      // pool buffers taken for the map
  const char* failure = nullptr; // why it failed (the caller panics)
};

// `Firmware` provides:
//   uefi::status get_memory_map(std::uint64_t* size, std::byte* buf, std::uint64_t* key,
//                               std::uint64_t* desc_size)
//   std::byte* allocate(std::uint64_t bytes)   (AllocatePool; nullptr on failure)
//   void free(std::byte* p)                    (FreePool)
//   uefi::status exit(std::uint64_t key)       (ExitBootServices)
// The first GetMemoryMap has no buffer and reports the size; the buffer comes from the
// pool with `exit_boot_slack_descriptors` of room and is replaced while it is too small,
// but only before the first failed ExitBootServices.
template <class Firmware>
exit_boot_result exit_boot_services(Firmware& fw) noexcept {
  exit_boot_result r;
  std::byte* buf = nullptr;
  std::uint64_t cap = 0;
  bool exit_failed = false;
  unsigned exits = 0;
  for (;;) {
    std::uint64_t size = cap, key = 0, dsize = 0;
    const uefi::status s = fw.get_memory_map(&size, buf, &key, &dsize);
    if (s == uefi::buffer_too_small) {
      if (exit_failed) {
        r.failure = "the memory map outgrew its buffer after a failed ExitBootServices";
        return r;
      }
      if (buf)
        fw.free(buf);
      buf = nullptr;
      if (r.allocations >= exit_boot_allocations) {
        r.failure = "the memory map kept outgrowing its buffer";
        return r;
      }
      cap = size + exit_boot_slack_descriptors * (dsize ? dsize : sizeof(uefi::memory_descriptor));
      buf = fw.allocate(cap);
      if (!buf) {
        r.failure = "AllocatePool for the memory map failed";
        return r;
      }
      ++r.allocations;
      continue;
    }
    if (s != uefi::success) {
      r.failure = "GetMemoryMap failed";
      return r;
    }
    if (fw.exit(key) == uefi::success) {
      r.map = buf;
      r.size = size;
      r.desc_size = dsize;
      return r;
    }
    exit_failed = true;
    if (++exits >= exit_boot_attempts) {
      r.failure = "ExitBootServices failed";
      return r;
    }
  }
}

// The real firmware as exit_boot_services' `Firmware`: pool buffers are EfiLoaderData,
// which stays the image's after ExitBootServices.
struct boot_firmware {
  boot_services* bs;
  void* image;
  status get_memory_map(std::uint64_t* size, std::byte* buf, std::uint64_t* key,
                        std::uint64_t* dsize) {
    std::uint32_t dver = 0;
    return bs->get_memory_map(size, reinterpret_cast<memory_descriptor*>(buf), key, dsize, &dver);
  }
  std::byte* allocate(std::uint64_t bytes) {
    void* p = nullptr;
    return bs->allocate_pool(loader_data, bytes, &p) == success ? static_cast<std::byte*>(p)
                                                                : nullptr;
  }
  void free(std::byte* p) { (void)bs->free_pool(p); }
  status exit(std::uint64_t key) { return bs->exit_boot_services(image, key); }
};

} // namespace vtr::uefi
