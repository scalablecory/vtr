// The no-OS runtime's memcpy, backward memmove, memcmp and memset, timed on the machine they
// run on (a QEMU image: the host's libc would measure something else), against the versions
// they replaced (bytewise memcmp, `std; rep movsb` backward, rep movsb and rep stosb at every
// size). memcmp compares equal buffers (a full scan); memmove copies with dst 8 bytes past
// src, the overlap that takes the backward path. The write of the timer's deadline is timed
// too: in a guest it leaves to the host. Then checks the runtime's results against
// bytewise references at every size to 300 and every alignment.
#include <cstdint>
#include <cstring>
#include <vtr/platform/platform.hpp>

namespace {
__attribute__((no_builtin)) int memcmp_bytes(const void* pa, const void* pb, std::size_t n) {
  auto* x = static_cast<const unsigned char*>(pa);
  auto* y = static_cast<const unsigned char*>(pb);
  for (std::size_t i = 0; i < n; ++i)
    if (x[i] != y[i])
      return x[i] < y[i] ? -1 : 1;
  return 0;
}
__attribute__((no_builtin)) void* memmove_std_rep(void* d, const void* s, std::size_t n) {
  auto* dp = static_cast<unsigned char*>(d) + n - 1;
  auto* sp = static_cast<const unsigned char*>(s) + n - 1;
  asm volatile("std; rep movsb; cld" : "+D"(dp), "+S"(sp), "+c"(n) : : "memory");
  return d;
}
__attribute__((no_builtin)) void* memcpy_rep(void* d, const void* s, std::size_t n) {
  void* r = d;
  asm volatile("rep movsb" : "+D"(d), "+S"(s), "+c"(n) : : "memory");
  return r;
}
__attribute__((no_builtin)) void* memset_rep(void* d, int v, std::size_t n) {
  void* r = d;
  asm volatile("rep stosb" : "+D"(d), "+c"(n) : "a"(v) : "memory");
  return r;
}

alignas(64) unsigned char a[65536 + 64], b[65536 + 64];

using cmp_fn = int (*)(const void*, const void*, std::size_t);
using copy_fn = void* (*)(void*, const void*, std::size_t);
using set_fn = void* (*)(void*, int, std::size_t);
cmp_fn volatile cmp_runtime = &memcmp, cmp_old = &memcmp_bytes;
copy_fn volatile move_runtime = &memmove, move_old = &memmove_std_rep, copy_runtime = &memcpy,
                 copy_old = &memcpy_rep;
set_fn volatile set_runtime = &memset, set_old = &memset_rep;

template <class F>
std::uint64_t ps_per_call(F&& f, std::size_t n) {
  const unsigned iters = n >= 4096 ? 2000 : 50000;
  std::uint64_t best = ~0ull;
  for (int round = 0; round < 5; ++round) {
    const auto t0 = vtr::platform::tsc_clock{}.now();
    for (unsigned i = 0; i < iters; ++i)
      f();
    const auto t1 = vtr::platform::tsc_clock{}.now();
    const auto per = static_cast<std::uint64_t>((t1.ns - t0.ns) * 1000 / iters);
    best = per < best ? per : best;
  }
  return best;
}

void row(const char* what, std::size_t n, std::uint64_t now, std::uint64_t old) {
  vtr::platform::print("%-18s %6zu B %7llu.%01llu ns (was %7llu.%01llu ns)\n", what, n,
                       static_cast<unsigned long long>(now / 1000),
                       static_cast<unsigned long long>(now % 1000 / 100),
                       static_cast<unsigned long long>(old / 1000),
                       static_cast<unsigned long long>(old % 1000 / 100));
}

// What the idle source writes each time the core goes idle, against a CPUID, which always
// leaves the guest. The deadline is minutes away, and disarmed at the end.
void timer_rows() {
  namespace cpu = vtr::x86_64::cpu;
  constexpr std::uint32_t ia32_tsc_deadline = 0x6e0;
  constexpr std::size_t few_rounds = 4096; // ps_per_call's shorter loop: these are slow
  const std::uint64_t later = cpu::rdtsc() + (std::uint64_t{1} << 40);
  const auto line = [](const char* what, std::uint64_t ps) {
    vtr::platform::print("%-24s %7llu.%01llu ns\n", what,
                         static_cast<unsigned long long>(ps / 1000),
                         static_cast<unsigned long long>(ps % 1000 / 100));
  };
  std::uint64_t tick = later;
  line("TSC-deadline write",
       ps_per_call([&] { cpu::wrmsr(ia32_tsc_deadline, ++tick); }, few_rounds));
  cpu::wrmsr(ia32_tsc_deadline, 0);
  line("CPUID", ps_per_call([] { (void)cpu::cpuid(0); }, few_rounds));
}

void fill(std::size_t n) {
  for (std::size_t i = 0; i < n; ++i)
    a[i] = b[i] = static_cast<unsigned char>(i * 7 + 3);
}

// The small sizes that most calls have, with both pointers on a cache line and one byte
// past it. memset's old form is rep stosb at every size.
void small_rows() {
  static constexpr std::size_t sizes[] = {0,  1,  2,  4,   7,   8,   12,   16,   24,
                                          32, 48, 64, 128, 256, 512, 1024, 2048, 4096};
  const auto line = [](const char* what, std::size_t n, std::uint64_t aligned, std::uint64_t off) {
    vtr::platform::print("%-10s %5zu B aligned %5llu.%01llu ns, off by 1 %5llu.%01llu ns\n", what,
                         n, static_cast<unsigned long long>(aligned / 1000),
                         static_cast<unsigned long long>(aligned % 1000 / 100),
                         static_cast<unsigned long long>(off / 1000),
                         static_cast<unsigned long long>(off % 1000 / 100));
  };
  fill(sizeof a);
  for (std::size_t n : sizes)
    line("memcmp", n, ps_per_call([n] { (void)cmp_runtime(a, b, n); }, n),
         ps_per_call([n] { (void)cmp_runtime(a + 1, b + 1, n); }, n));
  for (std::size_t n : sizes)
    line("memcpy", n, ps_per_call([n] { copy_runtime(b, a, n); }, n),
         ps_per_call([n] { copy_runtime(b + 1, a + 1, n); }, n));
  for (std::size_t n : sizes)
    line("memset", n, ps_per_call([n] { set_runtime(a, 0x5a, n); }, n),
         ps_per_call([n] { set_runtime(a + 1, 0x5a, n); }, n));
  for (std::size_t n : sizes)
    line("rep stosb", n, ps_per_call([n] { set_old(a, 0x5a, n); }, n),
         ps_per_call([n] { set_old(a + 1, 0x5a, n); }, n));
}

// memset at every size to 300 and every offset in 16 bytes: the bytes asked for hold the
// value's low byte, those around them what they held.
bool memset_right() {
  bool ok = true;
  for (std::size_t n = 0; n <= 300; ++n)
    for (std::size_t off = 0; off < 16; ++off) {
      fill(n + 64);
      ok &= set_runtime(a + 16 + off, 0x1a5, n) == a + 16 + off;
      for (std::size_t i = 0; i < n + 64; ++i)
        ok &= a[i] == (i >= 16 + off && i < 16 + off + n ? 0xa5 : b[i]);
    }
  return ok;
}
} // namespace

int vtr::platform::app_main() noexcept {
  static constexpr std::size_t sizes[] = {8, 32, 64, 256, 511, 512, 1500, 4096, 65536};
  for (std::size_t n : sizes) {
    // The copies below change a and b; memcmp must see equal buffers (a full scan). Before
    // 2026-12-09 only the first size did: later memcmp rows stopped at the first byte.
    fill(sizeof a);
    row("memcmp", n, ps_per_call([n] { (void)cmp_runtime(a, b, n); }, n),
        ps_per_call([n] { (void)cmp_old(a, b, n); }, n));
    row("memmove backward", n, ps_per_call([n] { move_runtime(a + 8, a, n); }, n),
        ps_per_call([n] { move_old(a + 8, a, n); }, n));
    row("memcpy", n, ps_per_call([n] { copy_runtime(b, a + 32, n); }, n),
        ps_per_call([n] { copy_old(b, a + 32, n); }, n));
  }
  small_rows();
  timer_rows();
  bool ok = memset_right();
  unsigned char ref[400];
  for (std::size_t n = 0; n <= 300; ++n)
    for (std::size_t off = 0; off < 8; ++off) {
      // memcmp: the sign at every position of a difference, both ways.
      fill(n + 16);
      ok &= cmp_runtime(a + off, b + off, n) == 0;
      for (std::size_t at = 0; at < n; at += (n > 40 ? 7 : 1)) {
        const unsigned char keep = a[off + at];
        a[off + at] = 0x10; // and 0x80 in b: unsigned bytes, so a < b
        b[off + at] = 0x80;
        ok &= cmp_runtime(a + off, b + off, n) < 0 && cmp_runtime(b + off, a + off, n) > 0;
        a[off + at] = b[off + at] = keep;
      }
      // memmove both ways with overlap, and memcpy, against a bytewise reference.
      for (std::size_t shift : {1u, 7u, 8u, 9u}) {
        fill(n + 32);
        for (std::size_t i = 0; i < n; ++i)
          ref[i] = a[off + i];
        move_runtime(a + off + shift, a + off, n); // dst after src: backward
        for (std::size_t i = 0; i < n; ++i)
          ok &= a[off + shift + i] == ref[i];
        fill(n + 32);
        for (std::size_t i = 0; i < n; ++i)
          ref[i] = a[off + shift + i];
        move_runtime(a + off, a + off + shift, n); // dst before src: forward
        for (std::size_t i = 0; i < n; ++i)
          ok &= a[off + i] == ref[i];
      }
      fill(n + 32);
      copy_runtime(b + off, a + 16, n);
      for (std::size_t i = 0; i < n; ++i)
        ok &= b[off + i] == a[16 + i];
    }
  print(ok ? "runtime bench ok\n" : "runtime bench FAILED\n");
  return ok ? 0 : 1;
}
