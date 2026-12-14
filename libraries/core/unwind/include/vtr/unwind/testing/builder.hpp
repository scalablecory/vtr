// Hand-written unwind tables for tests, the fuzz target's seeds and the benchmark: an
// .eh_frame of CIEs and FDEs with their call frame instructions, an .eh_frame_hdr search
// table over it, and a stack image. Hosted only (it allocates).
//
// The builder writes what a linker writes (LSB 5.0, sections 10.5 and 10.6): pc-relative
// sdata4 FDE pointers under a "zR" CIE, or absolute ones under a CIE without "R"; a
// datarel sdata4 search table. Addresses are the ones the test gives the sections.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <vtr/unwind/encoding.hpp>
#include <vtr/unwind/table.hpp>

namespace vtr::unwind::testing {

// Not an `error`: what `r.error_or(no_error)` gives for a success, so a check that a
// call failed with a code never reads the error of an expected that holds a value.
inline constexpr error no_error = static_cast<error>(0xff);

// Little-endian bytes with the DWARF integer forms.
class bytes {
public:
  bytes() = default;
  bytes(std::initializer_list<std::uint8_t> init) {
    for (const auto b : init) {
      u8(b);
    }
  }

  bytes& u8(std::uint64_t value) { return fixed(value, 1); }
  bytes& u16(std::uint64_t value) { return fixed(value, 2); }
  bytes& u32(std::uint64_t value) { return fixed(value, 4); }
  bytes& u64(std::uint64_t value) { return fixed(value, 8); }
  bytes& fixed(std::uint64_t value, std::size_t size) {
    for (std::size_t i = 0; i < size; ++i) {
      data_.push_back(static_cast<std::byte>(value >> (8 * i)));
    }
    return *this;
  }
  bytes& uleb(std::uint64_t value) {
    do {
      auto b = static_cast<std::uint8_t>(value & 0x7fU);
      value >>= 7;
      if (value != 0) {
        b |= 0x80U;
      }
      data_.push_back(static_cast<std::byte>(b));
    } while (value != 0);
    return *this;
  }
  bytes& sleb(std::int64_t value) {
    for (;;) {
      const auto b = static_cast<std::uint8_t>(static_cast<std::uint64_t>(value) & 0x7fU);
      value >>= 7;
      const bool done = (value == 0 && (b & 0x40U) == 0) || (value == -1 && (b & 0x40U) != 0);
      data_.push_back(static_cast<std::byte>(done ? b : (b | 0x80U)));
      if (done) {
        return *this;
      }
    }
  }
  bytes& str(std::string_view text) {
    for (const char c : text) {
      data_.push_back(static_cast<std::byte>(c));
    }
    data_.push_back(std::byte{0});
    return *this;
  }
  bytes& append(const bytes& other) {
    data_.insert(data_.end(), other.data_.begin(), other.data_.end());
    return *this;
  }
  // An expression block: its ULEB128 length, then its bytes.
  bytes& block(const bytes& expression) {
    uleb(expression.size());
    return append(expression);
  }
  void patch32(std::size_t at, std::uint32_t value) {
    for (std::size_t i = 0; i < 4; ++i) {
      data_[at + i] = static_cast<std::byte>(value >> (8 * i));
    }
  }

  [[nodiscard]] std::size_t size() const { return data_.size(); }
  [[nodiscard]] const std::vector<std::byte>& data() const { return data_; }
  std::vector<std::byte>& data() { return data_; }

private:
  std::vector<std::byte> data_;
};

// What a CIE says. `pcrel` selects "zR" with pcrel|sdata4 FDE pointers; otherwise the
// augmentation is `extra` alone (absolute, word-sized pointers).
struct cie_spec {
  std::uint64_t code_alignment = 1;
  std::int64_t data_alignment = -8;
  std::uint64_t return_column = 16;
  bool pcrel = true;
  bool signal_frame = false;     // adds "S"
  std::uint64_t personality = 0; // adds "P" (absptr) when not 0
  bool lsda = false;             // adds "L" (absptr)
  bytes instructions{};
};

// An .eh_frame at `address`, record by record.
template <class Word>
class eh_frame {
public:
  explicit eh_frame(Word address) : address_(address) {}

  // Appends a CIE; returns its offset.
  std::size_t cie(const cie_spec& spec) {
    const std::size_t at = out_.size();
    bytes body;
    body.u32(0).u8(1); // id, version 1
    std::string aug;
    bytes data;
    const bool z = spec.pcrel || spec.signal_frame || spec.personality != 0 || spec.lsda;
    if (z) {
      aug = "z";
      if (spec.personality != 0) {
        aug += 'P';
        data.u8(pe::absptr).fixed(spec.personality, sizeof(Word));
      }
      if (spec.lsda) {
        aug += 'L';
        data.u8(pe::absptr);
      }
      if (spec.pcrel) {
        aug += 'R';
        data.u8(pe::pcrel | pe::sdata4);
      }
      if (spec.signal_frame) {
        aug += 'S';
      }
    }
    body.str(aug).uleb(spec.code_alignment).sleb(spec.data_alignment).u8(spec.return_column);
    if (z) {
      body.block(data);
    }
    body.append(spec.instructions);
    record(body);
    forms_.push_back({at, spec.pcrel, z, spec.lsda});
    return at;
  }

  // Appends an FDE of the CIE at `cie_at` covering [begin, begin + length); returns its
  // offset.
  std::size_t fde(std::size_t cie_at, Word begin, Word length, const bytes& instructions,
                  Word lsda = 0) {
    const std::size_t at = out_.size();
    const cie_form& common = form(cie_at);
    bytes body;
    body.u32(static_cast<std::uint32_t>(at + 4 - cie_at));
    if (common.pcrel) {
      const Word place = static_cast<Word>(address_ + at + 8);
      body.u32(static_cast<std::uint32_t>(static_cast<std::uint64_t>(begin - place)));
      body.u32(length);
    } else {
      body.fixed(begin, sizeof(Word)).fixed(length, sizeof(Word));
    }
    if (common.augmented) {
      bytes data;
      if (common.lsda) {
        data.fixed(lsda, sizeof(Word));
      }
      body.block(data);
    }
    body.append(instructions);
    record(body);
    entries_.emplace_back(begin, at);
    return at;
  }

  void terminate() { out_.u32(0); }

  [[nodiscard]] section<Word> view() const {
    return {std::span<const std::byte>(out_.data()), address_};
  }
  bytes& raw() { return out_; }

  // The .eh_frame_hdr search table for the FDEs so far, placed at `hdr_address`.
  [[nodiscard]] bytes search_table(Word hdr_address) const {
    auto sorted = entries_;
    std::ranges::sort(sorted);
    bytes hdr;
    hdr.u8(1).u8(pe::pcrel | pe::sdata4).u8(pe::udata4).u8(pe::datarel | pe::sdata4);
    hdr.u32(static_cast<std::uint32_t>(static_cast<std::uint64_t>(address_ - (hdr_address + 4))));
    hdr.u32(static_cast<std::uint32_t>(sorted.size()));
    for (const auto& [begin, offset] : sorted) {
      hdr.u32(static_cast<std::uint32_t>(static_cast<std::uint64_t>(begin - hdr_address)));
      hdr.u32(
          static_cast<std::uint32_t>(static_cast<std::uint64_t>(address_ + offset - hdr_address)));
    }
    return hdr;
  }

private:
  void record(const bytes& body) {
    out_.u32(body.size());
    out_.append(body);
  }

  // What an FDE needs of its CIE.
  struct cie_form {
    std::size_t offset;
    bool pcrel;
    bool augmented;
    bool lsda;
  };
  [[nodiscard]] const cie_form& form(std::size_t cie_at) const {
    return *std::ranges::find(forms_, cie_at, &cie_form::offset);
  }

  Word address_;
  bytes out_;
  std::vector<std::pair<Word, std::size_t>> entries_;
  std::vector<cie_form> forms_;
};

// A stack image at `base`, written word by word (little-endian).
template <class Word>
class stack_image {
public:
  stack_image(Word base, std::size_t words) : base_(base), data_(words * sizeof(Word)) {}

  void store(Word address, Word value) {
    const std::size_t at = address - base_;
    for (std::size_t i = 0; i < sizeof(Word); ++i) {
      data_.at(at + i) = static_cast<std::byte>(static_cast<std::uint64_t>(value) >> (8 * i));
    }
  }
  [[nodiscard]] bounded_memory<Word> memory() const {
    return {section<Word>{std::span<const std::byte>(data_), base_}};
  }

private:
  Word base_;
  std::vector<std::byte> data_;
};

} // namespace vtr::unwind::testing
