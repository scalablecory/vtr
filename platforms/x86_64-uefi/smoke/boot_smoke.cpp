// Do-nothing image for the phase 0 QEMU job: prints a line on COM1 and exits QEMU.
#include <cstdint>

namespace {
inline void outb(std::uint16_t port, std::uint8_t v) {
  asm volatile("outb %0, %1" ::"a"(v), "Nd"(port));
}
inline std::uint8_t inb(std::uint16_t port) {
  std::uint8_t v;
  asm volatile("inb %1, %0" : "=a"(v) : "Nd"(port));
  return v;
}
void put(const char* s) {
  for (; *s; ++s) {
    while (!(inb(0x3f8 + 5) & 0x20)) {
    }
    outb(0x3f8, static_cast<std::uint8_t>(*s));
  }
}
const char* const message = "vtr boot smoke: hello\n"; // exercises a RELATIVE relocation
} // namespace

extern "C" __attribute__((ms_abi)) std::uint64_t efi_main(void*, void*) {
  put(message);
  outb(0xf4, 0x10);
  for (;;)
    asm volatile("hlt");
}
