// Exception entry keeps the interrupted code's SIMD and floating-point state (M3 review
// M3A-7): v0-v31, FPCR and FPSR hold known values while three device interrupts are taken,
// all inside one asm block so the compiler holds nothing there, and must read back
// unchanged. This catches a restore from the wrong slot or a missing FPCR/FPSR restore
// (entry resets both for the handler); it cannot catch a missing restore of a vector
// register no handler changes (today's handlers use none), which only a handler that
// vectorizes would expose.
#include <cstdint>
#include <cstring>
#include <vtr/platform/platform.hpp>

namespace {
alignas(16) std::uint8_t in[512];
alignas(16) std::uint8_t out[512];
} // namespace

int vtr::platform::app_main() noexcept {
  for (unsigned i = 0; i < sizeof in; ++i)
    in[i] = static_cast<std::uint8_t>(i * 37 + 11);
  // FPCR: round toward zero (RMode 0b11) and flush-to-zero; FPSR: every cumulative flag.
  const std::uint64_t fpcr_in = 0x01c00000, fpsr_in = 0x0800001f;
  std::uint64_t fpcr_out = 0, fpsr_out = 0;
  const auto before = interrupts_taken().device;
  asm volatile("msr daifset, #2" ::: "memory");
  for (unsigned line = 0; line < 3; ++line)
    self_interrupt(line); // pending at the GIC, taken when the block below unmasks
  const std::uint8_t* src = in;
  std::uint8_t* dst = out;
  asm volatile("mrs x12, fpcr\n"
               "msr fpcr, %[fc]\n"
               "msr fpsr, %[fs]\n"
               "ld1 {v0.16b-v3.16b}, [%[src]], #64\n"
               "ld1 {v4.16b-v7.16b}, [%[src]], #64\n"
               "ld1 {v8.16b-v11.16b}, [%[src]], #64\n"
               "ld1 {v12.16b-v15.16b}, [%[src]], #64\n"
               "ld1 {v16.16b-v19.16b}, [%[src]], #64\n"
               "ld1 {v20.16b-v23.16b}, [%[src]], #64\n"
               "ld1 {v24.16b-v27.16b}, [%[src]], #64\n"
               "ld1 {v28.16b-v31.16b}, [%[src]], #64\n"
               "msr daifclr, #2\n"
               "isb\n"
               "mov x11, #50000\n"
               "1: subs x11, x11, #1\n"
               "b.ne 1b\n"
               "msr daifset, #2\n"
               "st1 {v0.16b-v3.16b}, [%[dst]], #64\n"
               "st1 {v4.16b-v7.16b}, [%[dst]], #64\n"
               "st1 {v8.16b-v11.16b}, [%[dst]], #64\n"
               "st1 {v12.16b-v15.16b}, [%[dst]], #64\n"
               "st1 {v16.16b-v19.16b}, [%[dst]], #64\n"
               "st1 {v20.16b-v23.16b}, [%[dst]], #64\n"
               "st1 {v24.16b-v27.16b}, [%[dst]], #64\n"
               "st1 {v28.16b-v31.16b}, [%[dst]], #64\n"
               "mrs %[fco], fpcr\n"
               "mrs %[fso], fpsr\n"
               "msr fpcr, x12\n"
               "msr fpsr, xzr\n"
               "msr daifclr, #2\n"
               : [src] "+r"(src), [dst] "+r"(dst), [fco] "=&r"(fpcr_out), [fso] "=&r"(fpsr_out)
               : [fc] "r"(fpcr_in), [fs] "r"(fpsr_in)
               : "x11", "x12", "cc", "memory", "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7", "v8",
                 "v9", "v10", "v11", "v12", "v13", "v14", "v15", "v16", "v17", "v18", "v19", "v20",
                 "v21", "v22", "v23", "v24", "v25", "v26", "v27", "v28", "v29", "v30", "v31");
  const auto taken = interrupts_taken().device - before;
  const bool same = std::memcmp(in, out, sizeof in) == 0;
  print("simd: %llu interrupts taken, vector registers %s, fpcr 0x%llx, fpsr 0x%llx\n",
        static_cast<unsigned long long>(taken), same ? "kept" : "CHANGED",
        static_cast<unsigned long long>(fpcr_out), static_cast<unsigned long long>(fpsr_out));
  if (taken == 3 && same && fpcr_out == fpcr_in && fpsr_out == fpsr_in) {
    print("simd demo ok\n");
    return 0;
  }
  return 1;
}
