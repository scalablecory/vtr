// What probe_test.html calls to see the runtime and the page's side at their limits.
#include <cstdint>
#include <cstring>
#include <string_view>
#include <vtr/wasm/module.hpp>

namespace {
constinit vtr::wasm::text_buffer<64> shared;

// Set by a constructor that has to run, once, before any export. Volatile, or the compiler
// runs it and stores its result in the module.
struct counted {
  counted() { runs = runs + 1; }
  static inline volatile int runs = 0;
};
counted at_start;

unsigned char block[64];
} // namespace

VTR_WASM_TEXT(shared)

// The text with its bytes in the other order: twice gives it back.
VTR_WASM_EXPORT(turned) unsigned turned(unsigned length) {
  const std::string_view sent = shared.received(length);
  char out[64];
  for (std::size_t i = 0; i < sent.size(); ++i)
    out[i] = sent[sent.size() - 1 - i];
  return shared.answer({out, sent.size()});
}
VTR_WASM_EXPORT(echo) unsigned echo(unsigned length) {
  return shared.answer(shared.received(length));
}
VTR_WASM_EXPORT(constructed) int constructed() { return counted::runs; }

// Writes `count` bytes at `to` that depend on `seed`, and answers with a number of its own.
VTR_WASM_IMPORT(fill) double page_fill(void* to, unsigned count, double seed);
// What the page answered, and the sum of what it wrote into three bytes of eight.
VTR_WASM_EXPORT(filled) double filled(double seed) {
  std::memset(block, 1, 8);
  const double answer = page_fill(block + 2, 3, seed);
  int sum = 0;
  for (int i = 0; i < 8; ++i)
    sum += block[i];
  return answer * 1000 + sum;
}

// The C memory functions through pointers, so that the compiler calls them: the number of the
// first that is wrong, or 0.
VTR_WASM_EXPORT(memory_fault) int memory_fault() {
  void* (*volatile move)(void*, const void*, std::size_t) = std::memmove;
  void* (*volatile copy)(void*, const void*, std::size_t) = std::memcpy;
  void* (*volatile fill)(void*, int, std::size_t) = std::memset;
  int (*volatile compare)(const void*, const void*, std::size_t) = std::memcmp;
  std::size_t (*volatile length)(const char*) = std::strlen;
  const auto refill = [] {
    for (int i = 0; i < 64; ++i)
      block[i] = static_cast<unsigned char>(i);
  };
  refill();
  if (move(block + 1, block, 40) != block + 1 || block[0] != 0 || block[1] != 0 ||
      block[40] != 39 || block[41] != 41)
    return 1;
  refill();
  if (move(block, block + 1, 40) != block || block[0] != 1 || block[39] != 40 || block[40] != 40)
    return 2;
  refill();
  if (copy(block + 32, block, 16) != block + 32 || block[32] != 0 || block[47] != 15 ||
      block[48] != 48)
    return 3;
  if (fill(block, 0x1ff, 3) != block || block[0] != 0xff || block[2] != 0xff || block[3] != 3)
    return 4;
  if (compare("ab\x80", "ab\x01", 3) <= 0 || compare("aa", "ab", 2) >= 0 ||
      compare("ab", "ac", 1) != 0)
    return 5;
  return length("seven c") == 7 && length("") == 0 ? 0 : 6;
}

VTR_WASM_EXPORT(fail) void fail() { vtr::panic("asked to fail"); }

// Fills the stack; the depth keeps the calls from becoming a loop.
VTR_WASM_EXPORT(dig) int dig(int depth) {
  volatile char room[1024];
  room[depth & 1023] = static_cast<char>(depth);
  return depth == 0 ? 0 : dig(depth - 1) + room[depth & 1023];
}
