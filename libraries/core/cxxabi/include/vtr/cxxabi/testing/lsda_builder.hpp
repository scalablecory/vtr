// Hand-written LSDAs for tests, the fuzz target's seeds and the benchmark: the header,
// call-site table, action table, type table and exception specifications of lsda.hpp,
// in the encodings GCC and Clang use (call sites in ULEB128 or udata4; types absolute,
// or pc-relative as a position-independent image has them). Hosted only (it allocates).
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include <vtr/unwind/encoding.hpp>
#include <vtr/unwind/testing/builder.hpp>

namespace vtr::cxxabi::testing {

// One call-site record: offsets from the function's start (the pad from LPStart, 0 for
// none), and the 0-based index of its action chain in `lsda_spec::chains`, or -1 for
// none.
struct call_site_spec {
  std::uint64_t start = 0;
  std::uint64_t length = 0;
  std::uint64_t landing_pad = 0;
  int chain = -1;
};

// An LSDA's contents. `chains` are lists of filters (> 0 a type index, 0 a cleanup,
// < 0 the 1-based index of an entry of `specs`, negated; a negative filter past `specs`
// is written as it is); the builder lays out the records and their displacements. `types` are
// type-info addresses, index 1 first.
struct lsda_spec {
  std::uint8_t call_site_encoding = unwind::pe::uleb128;
  std::uint8_t type_encoding = unwind::pe::udata4; // pe::omit: no type table
  bool landing_base = false;                       // write an LPStart (absolute, udata4)
  std::uint32_t landing_base_value = 0;
  std::vector<call_site_spec> sites;
  std::vector<std::vector<std::int64_t>> chains;
  std::vector<std::uint64_t> types;
  std::vector<std::vector<std::uint64_t>> specs; // each a list of type indices
};

// The bytes of `spec` as they sit at `address` (the base of pc-relative type entries).
template <class Word>
std::vector<std::byte> build_lsda(const lsda_spec& spec, Word address) {
  using unwind::testing::bytes;
  // Exception specifications, after the type table's end.
  bytes spec_bytes;
  std::vector<std::int64_t> spec_offsets(spec.specs.size());
  for (std::size_t i = 0; i < spec.specs.size(); ++i) {
    spec_offsets[i] = static_cast<std::int64_t>(spec_bytes.size());
    for (const std::uint64_t index : spec.specs[i]) {
      spec_bytes.uleb(index);
    }
    spec_bytes.uleb(0);
  }
  // The action table: each chain's records in order, each record's next field pointing
  // at the record after it (a displacement of 1: the field is one byte).
  bytes actions;
  std::vector<std::uint64_t> chain_offsets(spec.chains.size());
  for (std::size_t c = 0; c < spec.chains.size(); ++c) {
    const auto& chain = spec.chains[c];
    chain_offsets[c] = actions.size() + 1;
    for (std::size_t r = 0; r < chain.size(); ++r) {
      std::int64_t filter = chain[r];
      if (filter < 0 && static_cast<std::size_t>(-filter - 1) < spec_offsets.size()) {
        filter = -(spec_offsets[static_cast<std::size_t>(-filter - 1)] + 1);
      }
      actions.sleb(filter);
      actions.sleb(r + 1 < chain.size() ? 1 : 0);
    }
  }
  bytes sites;
  const auto put = [&](std::uint64_t v) {
    if ((spec.call_site_encoding & 0x0fU) == unwind::pe::uleb128) {
      sites.uleb(v);
    } else {
      sites.u32(v);
    }
  };
  for (const auto& s : spec.sites) {
    put(s.start);
    put(s.length);
    put(s.landing_pad);
    sites.uleb(s.chain < 0 ? 0 : chain_offsets.at(static_cast<std::size_t>(s.chain)));
  }
  bytes tail;
  tail.u8(spec.call_site_encoding).uleb(sites.size()).append(sites).append(actions);

  bytes out;
  out.u8(spec.landing_base ? unwind::pe::udata4 : unwind::pe::omit);
  if (spec.landing_base) {
    out.u32(spec.landing_base_value);
  }
  out.u8(spec.type_encoding);
  if (spec.type_encoding == unwind::pe::omit) {
    out.append(tail);
  } else {
    // The offset counts from just after itself to the type table's end; index 1 is the
    // entry just before the end.
    const std::size_t type_size = unwind::encoded_size<Word>(spec.type_encoding);
    out.uleb(tail.size() + spec.types.size() * type_size);
    out.append(tail);
    for (std::size_t i = spec.types.size(); i > 0; --i) {
      std::uint64_t raw = spec.types[i - 1];
      if (raw != 0 && (spec.type_encoding & 0x70U) == unwind::pe::pcrel) { // 0 stays 0
        raw -= static_cast<std::uint64_t>(address) + out.size();
      }
      out.fixed(raw, type_size);
    }
    out.append(spec_bytes);
  }
  return out.data();
}

} // namespace vtr::cxxabi::testing
