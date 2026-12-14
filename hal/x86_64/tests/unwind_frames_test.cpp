// The unwinder on real frames and compiler-emitted tables, on an x86-64 Linux host: the
// test binary's own .eh_frame_hdr (found through dl_iterate_phdr), the register capture
// and restore of src/unwind_registers.cpp, and a walk checked against the return
// addresses the compiler reports. The restore resumes a caller at its call's return
// address with a marker in rax, as a landing pad is entered, and the caller's
// callee-saved values must survive the frames unwound over.
#include <link.h>

#include <cstdint>
#include <cstring>

#include <vtr/testing/testing.hpp>
#include <vtr/unwind/frame.hpp>

#if defined(__SANITIZE_ADDRESS__)
#define VTR_UNWIND_TEST_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define VTR_UNWIND_TEST_ASAN 1
#endif
#endif
#if defined(__SANITIZE_THREAD__)
#define VTR_UNWIND_TEST_TSAN 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define VTR_UNWIND_TEST_TSAN 1
#endif
#endif
#if VTR_UNWIND_TEST_ASAN
extern "C" void __asan_handle_no_return();
#endif

using namespace vtr::unwind;

namespace {

using word = std::uint64_t;

// The test binary's tables: .eh_frame_hdr from PT_GNU_EH_FRAME, and .eh_frame from the
// header's pointer to the end of the loaded segment holding it.
tables<word> own_tables() {
  struct found {
    tables<word> t;
  } out{};
  dl_iterate_phdr(
      [](dl_phdr_info* info, std::size_t, void* data) -> int {
        auto* result = static_cast<found*>(data);
        const ElfW(Phdr)* hdr = nullptr;
        for (int i = 0; i < info->dlpi_phnum; ++i) {
          if (info->dlpi_phdr[i].p_type == PT_GNU_EH_FRAME) {
            hdr = &info->dlpi_phdr[i];
          }
        }
        if (hdr == nullptr) {
          return 1; // the first object is the executable: stop either way
        }
        const word hdr_at = info->dlpi_addr + hdr->p_vaddr;
        const auto* bytes = reinterpret_cast<const std::byte*>(hdr_at);
        std::int32_t rel = 0;
        std::memcpy(&rel, bytes + 4, 4); // eh_frame_ptr: pcrel sdata4
        const word frame_at = hdr_at + 4 + static_cast<word>(static_cast<std::int64_t>(rel));
        word segment_end = frame_at;
        for (int i = 0; i < info->dlpi_phnum; ++i) {
          const auto& ph = info->dlpi_phdr[i];
          const word begin = info->dlpi_addr + ph.p_vaddr;
          if (ph.p_type == PT_LOAD && frame_at >= begin && frame_at < begin + ph.p_memsz) {
            segment_end = begin + ph.p_memsz;
          }
        }
        result->t.eh_frame_hdr = {
            std::span<const std::byte>(bytes, static_cast<std::size_t>(hdr->p_memsz)), hdr_at};
        result->t.eh_frame = {
            std::span<const std::byte>(reinterpret_cast<const std::byte*>(frame_at),
                                       static_cast<std::size_t>(segment_end - frame_at)),
            frame_at};
        return 1;
      },
      &out);
  return out.t;
}

// The walk: each frame's pc, as the cursor found it.
struct walked {
  word pcs[8]{};
  std::size_t count = 0;
  error failure = error::no_entry;
};

[[gnu::noinline]] walked walk_here(word* out_own_return) {
  *out_own_return = reinterpret_cast<word>(__builtin_return_address(0));
  registers<x86_64> regs;
  vtr_unwind_capture(&regs);
  const auto tabs = own_tables();
  const direct_memory<word> memory;
  cursor<x86_64, direct_memory<word>> c(tabs, memory, regs);
  walked out;
  for (; out.count < 8; ++out.count) {
    const auto located = c.locate();
    if (!located || !*located) {
      out.failure = located ? error::no_entry : located.error();
      break;
    }
    out.pcs[out.count] = c.context().regs.pc;
    if (const auto s = c.step(); !s) {
      out.failure = s.error();
      break;
    }
  }
  return out;
}

[[gnu::noinline]] walked second(word* out_returns) {
  out_returns[1] = reinterpret_cast<word>(__builtin_return_address(0));
  walked w = walk_here(&out_returns[0]);
  asm volatile("" ::: "memory"); // not a tail call
  return w;
}

[[gnu::noinline]] walked first(word* out_returns) {
  out_returns[2] = reinterpret_cast<word>(__builtin_return_address(0));
  walked w = second(out_returns);
  asm volatile("" ::: "memory");
  return w;
}

} // namespace

TEST_CASE("unwind frames: a walk from a capture visits the callers the compiler reports") {
  word returns[3]{};
  const walked w = first(returns);
  REQUIRE(w.count >= 4);
  // pcs[0] is walk_here after its capture call; then the return addresses into
  // second, first and this test case.
  CHECK_EQ(w.pcs[1], returns[0]);
  CHECK_EQ(w.pcs[2], returns[1]);
  CHECK_EQ(w.pcs[3], returns[2]);
}

namespace {

constexpr word marker = 0x5eed5eed5eedULL;
constexpr word canary = 0xca9a12ca9a12ULL;
volatile int sink = 0;
word target_rsp = 0;   // the rsp the last restore installed
word below_target = 0; // the word below it, as the resumed frame first saw it

word catcher(int depth, word* out_live);
word throw_from(int depth, word target);

// Each level is a real call (a compiler may turn direct self-recursion into a loop).
word (*volatile recurse)(int, word) = &throw_from;

// Unwinds from the innermost of `depth` nested calls up to the frame of the function at
// `target`, and resumes it at its call's return address with `marker` as the call's
// result. The steps taken are the frames found, so the frame count is the compiler's.
[[gnu::noinline]] word throw_from(int depth, word target) {
  // Live values across the nested call: the compiler keeps them in callee-saved
  // registers, so each frame saves and clobbers the caller's.
  const word a = static_cast<word>(sink) + 11 * static_cast<word>(depth);
  const word b = a * 3 + 1;
  const word c = b ^ 0x55;
  const word d = c + a;
  const word e = d * 7;
  if (depth > 0) {
    const word r = recurse(depth - 1, target);
    return r + a + b + c + d + e;
  }
  registers<x86_64> regs;
  vtr_unwind_capture(&regs);
  const auto tabs = own_tables();
  const direct_memory<word> memory;
  cursor<x86_64, direct_memory<word>> cur(tabs, memory, regs);
  for (int i = 0;; ++i) {
    const auto located = cur.locate();
    if (i > 16 || !located || !*located) {
      return 1; // the caller sees 1, not the marker
    }
    if (cur.context().region_start == target) {
      break;
    }
    if (!cur.step()) {
      return 1;
    }
  }
  registers<x86_64> resume = cur.context().regs;
  resume.value[0] = marker; // rax: the call's result
  // The word below the target's rsp: a restore must not write it (it is the abandoned
  // frames' memory, and an interrupt may be using it).
  target_rsp = resume.value[x86_64::stack_pointer];
  *reinterpret_cast<volatile word*>(target_rsp - sizeof(word)) = canary;
#if VTR_UNWIND_TEST_ASAN
  __asan_handle_no_return(); // the frames left behind are unpoisoned, as for a throw
#endif
  vtr_unwind_restore(&resume);
}

[[gnu::noinline]] word catcher(int depth, word* out_live) {
  const word p = static_cast<word>(sink) + 1000;
  const word q = p * 5;
  const word r = q ^ 0xabcdef;
  const word s = r + p * 3;
  const word t = s * 13;
  const word got = recurse(depth, reinterpret_cast<word>(&catcher));
  // Read before anything else runs on this stack (nothing below rsp is written until the
  // next call; the System V red zone keeps signal handlers off it).
  below_target = *reinterpret_cast<volatile word*>(target_rsp - sizeof(word));
  out_live[0] = p;
  out_live[1] = q;
  out_live[2] = r;
  out_live[3] = s;
  out_live[4] = t;
  return got;
}

} // namespace

TEST_CASE("unwind frames: restore resumes a caller with its callee-saved values intact") {
#if VTR_UNWIND_TEST_TSAN
  SKIP("TSan's shadow call stack does not follow a jump over frames it did not see return");
#endif
  for (int depth = 0; depth < 4; ++depth) {
    word live[5]{};
    const word got = catcher(depth, live);
    CHECK_EQ(got, marker);
    CHECK_EQ(live[0], 1000U);
    CHECK_EQ(live[1], 5000U);
    CHECK_EQ(live[2], 5000U ^ 0xabcdefU);
    CHECK_EQ(live[3], (5000U ^ 0xabcdefU) + 3000U);
    CHECK_EQ(live[4], ((5000U ^ 0xabcdefU) + 3000U) * 13U);
  }
}

TEST_CASE("unwind frames: restore writes nothing below the target stack pointer") {
#if VTR_UNWIND_TEST_TSAN
  SKIP("TSan's shadow call stack does not follow a jump over frames it did not see return");
#endif
  word live[5]{};
  below_target = 0;
  CHECK_EQ(catcher(2, live), marker);
  CHECK_EQ(below_target, canary);
}
