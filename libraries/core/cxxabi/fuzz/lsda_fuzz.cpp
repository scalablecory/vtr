// Fuzzes the LSDA parser and the personality's decision on a .gcc_except_table it does
// not trust: the header, the call-site search at eight pcs, each call site's action
// chain, its type-table entries and exception specifications, for a native and a foreign
// exception and in a forced unwind, with 64-bit or 32-bit addresses. Every load (an
// indirect type entry) goes through bounded_memory over the table, so nothing outside
// the input is read; max_actions and max_spec_types end every chain.
//
// Input: flags (1 byte: bit 0 32-bit addresses, bit 1 a native exception), the LSDA's
// offset in the table (2 bytes LE), eight pc offsets from the function's start (2 bytes
// LE each), then the table. Seeds: fuzz/corpus/, from fuzz/seeds.py.
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <vtr/cxxabi/lsda.hpp>
#include <vtr/cxxabi/personality.hpp>

using namespace vtr::cxxabi;

namespace {

constexpr std::size_t pcs = 8;
constexpr std::size_t prefix = 3 + 2 * pcs;

// Catches the types whose address has bit 3 set: a fixed, input-driven answer.
template <class Word>
struct matcher {
  bool is_native;
  [[nodiscard]] bool native() const { return is_native; }
  bool catches(Word type) { return ((type >> 3) & 1U) != 0; }
};

template <class Word>
void run(std::span<const std::byte> bytes, std::size_t lsda_offset, bool native,
         const std::array<Word, pcs>& offsets) {
  constexpr Word table_at = 0x50000;
  constexpr Word region = 0x1000;
  const vtr::unwind::section<Word> table{bytes, table_at};
  const vtr::unwind::bounded_memory<Word> memory{table};
  const Word lsda = static_cast<Word>(table_at + lsda_offset);
  const auto header = parse_header(table, lsda, region, memory);
  if (!header) {
    return;
  }
  matcher<Word> m{native};
  for (const Word offset : offsets) {
    const Word ip = region + offset;
    for (const bool catches : {true, false}) {
      (void)decide(table, lsda, region, ip, catches, m, memory);
    }
    const auto site = find_call_site(table, *header, region, ip, memory);
    if (!site || !*site || (*site)->action == 0) {
      continue;
    }
    (void)walk_actions(table, *header, (*site)->action, [&](std::int64_t filter) {
      if (filter > 0) {
        (void)type_at(table, *header, static_cast<std::uint64_t>(filter), memory);
      } else if (filter < 0) {
        (void)walk_spec(table, *header, filter, memory, [](Word) { return true; });
      }
      return true;
    });
  }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < prefix) {
    return 0;
  }
  const auto* in = reinterpret_cast<const std::byte*>(data);
  const std::size_t lsda_offset = data[1] | (data[2] << 8);
  std::array<std::uint16_t, pcs> offsets{};
  for (std::size_t i = 0; i < pcs; ++i) {
    offsets[i] = static_cast<std::uint16_t>(data[3 + 2 * i] | (data[4 + 2 * i] << 8));
  }
  // The table in a heap buffer of exactly its size, so a read past it is an ASan report.
  const std::vector<std::byte> table(in + prefix, in + size);
  const bool native = (data[0] & 2U) != 0;
  if ((data[0] & 1U) != 0) {
    std::array<std::uint32_t, pcs> narrow{};
    for (std::size_t i = 0; i < pcs; ++i) {
      narrow[i] = offsets[i];
    }
    run<std::uint32_t>(table, lsda_offset, native, narrow);
  } else {
    std::array<std::uint64_t, pcs> wide{};
    for (std::size_t i = 0; i < pcs; ++i) {
      wide[i] = offsets[i];
    }
    run<std::uint64_t>(table, lsda_offset, native, wide);
  }
  return 0;
}
