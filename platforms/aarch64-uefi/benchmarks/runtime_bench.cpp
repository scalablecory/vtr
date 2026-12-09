// The no-OS runtime's memcpy, backward memmove, memset and memcmp on AArch64 (the
// word-loop paths of platforms/uefi-common/src/runtime.cpp; x86-64 uses rep movsb), timed
// in the image against bytewise loops, then checked against bytewise references at every
// size to 300 and every alignment. Under TCG the times say how the code compares with a
// byte loop, not what an Arm core would take.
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
__attribute__((no_builtin)) void* memmove_bytes(void* d, const void* s, std::size_t n) {
  auto* dp = static_cast<volatile unsigned char*>(d);
  auto* sp = static_cast<const unsigned char*>(s);
  for (std::size_t i = n; i > 0; --i)
    dp[i - 1] = sp[i - 1];
  return d;
}
__attribute__((no_builtin)) void* memcpy_bytes(void* d, const void* s, std::size_t n) {
  auto* dp = static_cast<volatile unsigned char*>(d);
  auto* sp = static_cast<const unsigned char*>(s);
  for (std::size_t i = 0; i < n; ++i)
    dp[i] = sp[i];
  return d;
}
__attribute__((no_builtin)) void* memset_bytes(void* d, int c, std::size_t n) {
  auto* dp = static_cast<volatile unsigned char*>(d);
  for (std::size_t i = 0; i < n; ++i)
    dp[i] = static_cast<unsigned char>(c);
  return d;
}

alignas(64) unsigned char a[65536 + 64], b[65536 + 64];

using cmp_fn = int (*)(const void*, const void*, std::size_t);
using copy_fn = void* (*)(void*, const void*, std::size_t);
using set_fn = void* (*)(void*, int, std::size_t);
cmp_fn volatile cmp_runtime = &memcmp, cmp_old = &memcmp_bytes;
copy_fn volatile move_runtime = &memmove, move_old = &memmove_bytes, copy_runtime = &memcpy,
                 copy_old = &memcpy_bytes;
set_fn volatile set_runtime = &memset, set_old = &memset_bytes;

template <class F>
std::uint64_t ps_per_call(F&& f, std::size_t n) {
  const unsigned iters = n >= 4096 ? 50 : 2000;
  std::uint64_t best = ~0ull;
  for (int round = 0; round < 3; ++round) {
    const auto t0 = vtr::platform::clock{}.now();
    for (unsigned i = 0; i < iters; ++i)
      f();
    const auto t1 = vtr::platform::clock{}.now();
    const auto per = static_cast<std::uint64_t>((t1.ns - t0.ns) * 1000 / iters);
    best = per < best ? per : best;
  }
  return best;
}

void row(const char* what, std::size_t n, std::uint64_t now, std::uint64_t old) {
  vtr::platform::print("%-18s %6zu B %9llu.%01llu ns (bytewise %9llu.%01llu ns)\n", what, n,
                       static_cast<unsigned long long>(now / 1000),
                       static_cast<unsigned long long>(now % 1000 / 100),
                       static_cast<unsigned long long>(old / 1000),
                       static_cast<unsigned long long>(old % 1000 / 100));
}

void fill(std::size_t n) {
  for (std::size_t i = 0; i < n; ++i)
    a[i] = b[i] = static_cast<unsigned char>(i * 7 + 3);
}
} // namespace

int vtr::platform::app_main() noexcept {
  static constexpr std::size_t sizes[] = {8, 64, 512, 1500, 65536};
  for (std::size_t n : sizes) {
    // The copies below change a and b; memcmp must see equal buffers (a full scan).
    fill(sizeof a);
    row("memcmp", n, ps_per_call([n] { (void)cmp_runtime(a, b, n); }, n),
        ps_per_call([n] { (void)cmp_old(a, b, n); }, n));
    row("memmove backward", n, ps_per_call([n] { move_runtime(a + 8, a, n); }, n),
        ps_per_call([n] { move_old(a + 8, a, n); }, n));
    row("memcpy", n, ps_per_call([n] { copy_runtime(b, a + 32, n); }, n),
        ps_per_call([n] { copy_old(b, a + 32, n); }, n));
    row("memset", n, ps_per_call([n] { set_runtime(b, 0x5a, n); }, n),
        ps_per_call([n] { set_old(b, 0x5a, n); }, n));
  }
  bool ok = true;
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
      // memset: exactly the range, the bytes on either side untouched.
      fill(n + 32);
      set_runtime(b + off + 8, 0xa5, n);
      for (std::size_t i = 0; i < n + 24; ++i)
        ok &= b[off + i] == (i >= 8 && i < n + 8 ? 0xa5 : a[off + i]);
    }
  print(ok ? "runtime bench ok\n" : "runtime bench FAILED\n");
  return ok ? 0 : 1;
}
