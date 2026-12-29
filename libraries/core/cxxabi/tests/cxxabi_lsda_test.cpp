// The LSDA parser (lsda.hpp) over hand-written tables: the header and its optional
// fields, the call-site search in both encodings GCC and Clang use, action chains,
// type-table entries (absolute and pc-relative), exception specifications, and every
// bound: a truncated table, a chain that loops, an entry before the section.
#include <cstddef>
#include <cstdint>
#include <vector>

#include <vtr/cxxabi/lsda.hpp>
#include <vtr/cxxabi/testing/lsda_builder.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/unwind/testing/builder.hpp>

using namespace vtr::cxxabi;
using vtr::cxxabi::testing::build_lsda;
using vtr::cxxabi::testing::lsda_spec;
using vtr::unwind::bounded_memory;
using vtr::unwind::error;
using vtr::unwind::section;
using vtr::unwind::testing::no_error;
namespace pe = vtr::unwind::pe;

namespace {

using word = std::uint64_t;
constexpr word table_at = 0x50000;
constexpr word fn = 0x401000;
constexpr std::size_t lead = 16; // bytes of another function's table before this LSDA
const bounded_memory<word> no_memory{};

// The section: `lead` bytes, then the LSDA (at table_at + lead).
struct placed {
  std::vector<std::byte> bytes;
  explicit placed(const lsda_spec& spec) : bytes(lead) {
    const auto lsda = build_lsda<word>(spec, table_at + lead);
    bytes.insert(bytes.end(), lsda.begin(), lsda.end());
  }
  [[nodiscard]] section<word> view() const { return {bytes, table_at}; }
  static constexpr word lsda() { return table_at + lead; }
};

lsda_spec three_sites() {
  return lsda_spec{.sites = {{.start = 0x10, .length = 0x8, .landing_pad = 0x40, .chain = 0},
                             {.start = 0x20, .length = 0x4, .landing_pad = 0},
                             {.start = 0x30, .length = 0x10, .landing_pad = 0x50, .chain = 1}},
                   .chains = {{1, 0}, {2}},
                   .types = {0xaaaa, 0},
                   .specs = {}};
}

} // namespace

TEST_CASE("lsda: the header gives LPStart, the type table's end and the call sites") {
  const placed p(three_sites());
  const auto h = parse_header(p.view(), placed::lsda(), fn, no_memory);
  REQUIRE(h.has_value());
  CHECK_EQ(h->landing_base, fn); // no LPStart: the function's start
  CHECK_EQ(h->type_encoding, pe::udata4);
  CHECK(h->call_sites < h->call_sites_end);
  CHECK(h->types_end <= p.bytes.size());
  CHECK_EQ(h->types_end, p.bytes.size()); // no specifications: the table ends the LSDA

  lsda_spec with_base = three_sites();
  with_base.landing_base = true;
  with_base.landing_base_value = 0x7000;
  const placed q(with_base);
  const auto hq = parse_header(q.view(), placed::lsda(), fn, no_memory);
  REQUIRE(hq.has_value());
  CHECK_EQ(hq->landing_base, 0x7000U);
  // A landing pad counts from LPStart, not from the function's start.
  const auto site = find_call_site(q.view(), *hq, fn, fn + 0x10, no_memory);
  REQUIRE(site.has_value() && site->has_value());
  CHECK_EQ((*site)->landing_pad, 0x7040U);
  CHECK_EQ((*site)->start, fn + 0x10);
}

TEST_CASE("lsda: the call site holding the pc, its landing pad from LPStart") {
  for (const std::uint8_t encoding : {pe::uleb128, pe::udata4}) {
    lsda_spec spec = three_sites();
    spec.call_site_encoding = encoding;
    const placed p(spec);
    const auto h = parse_header(p.view(), placed::lsda(), fn, no_memory);
    REQUIRE(h.has_value());
    const auto at = [&](word ip) { return find_call_site(p.view(), *h, fn, ip, no_memory); };
    const auto first = at(fn + 0x10);
    REQUIRE(first.has_value() && first->has_value());
    CHECK_EQ((*first)->start, fn + 0x10);
    CHECK_EQ((*first)->end, fn + 0x18);
    CHECK_EQ((*first)->landing_pad, fn + 0x40);
    CHECK_EQ((*first)->action, 1U);
    CHECK(at(fn + 0x17)->has_value());
    CHECK(!at(fn + 0x18)->has_value()); // between sites: none covers it
    CHECK(!at(fn + 0x0f)->has_value()); // before the first
    const auto no_pad = at(fn + 0x21);
    REQUIRE(no_pad.has_value() && no_pad->has_value());
    CHECK_EQ((*no_pad)->landing_pad, 0U);
    CHECK_EQ((*no_pad)->action, 0U);
    const auto last = at(fn + 0x3f);
    REQUIRE(last.has_value() && last->has_value());
    CHECK_EQ((*last)->landing_pad, fn + 0x50);
    CHECK(!at(fn + 0x40)->has_value()); // past the last
  }
}

TEST_CASE("lsda: an action chain's filters in order, ending at a zero displacement") {
  const placed p(lsda_spec{.sites = {{.start = 0, .length = 4, .landing_pad = 8, .chain = 1}},
                           .chains = {{0}, {3, 2, -1, 0}},
                           .types = {1, 2, 3},
                           .specs = {{1}}});
  const auto h = parse_header(p.view(), placed::lsda(), fn, no_memory);
  REQUIRE(h.has_value());
  const auto site = find_call_site(p.view(), *h, fn, fn, no_memory);
  REQUIRE(site.has_value() && site->has_value());
  std::vector<std::int64_t> seen;
  const auto r = walk_actions(p.view(), *h, (*site)->action, [&](std::int64_t f) {
    seen.push_back(f);
    return true;
  });
  CHECK(r.has_value());
  REQUIRE(seen.size() == 4U);
  CHECK_EQ(seen[0], 3);
  CHECK_EQ(seen[1], 2);
  CHECK_EQ(seen[2], -1);
  CHECK_EQ(seen[3], 0);
  // The visitor stops the walk.
  seen.clear();
  (void)walk_actions(p.view(), *h, (*site)->action, [&](std::int64_t f) {
    seen.push_back(f);
    return false;
  });
  CHECK_EQ(seen.size(), 1U);
  // An action past the table, and action 0 (no chain), are refused.
  CHECK(walk_actions(p.view(), *h, 4096, [](std::int64_t) { return true; }).error_or(no_error) ==
        error::truncated);
  CHECK(walk_actions(p.view(), *h, 0, [](std::int64_t) { return true; }).error_or(no_error) ==
        error::truncated);
}

TEST_CASE("lsda: a chain that loops is cut at max_actions records") {
  // A hand-written LSDA: no type table, one call site with action 1, and a record whose
  // next field points back at itself (displacement -1 from the field = the filter).
  vtr::unwind::testing::bytes b;
  b.u8(pe::omit).u8(pe::omit).u8(pe::uleb128).uleb(4).uleb(0).uleb(4).uleb(8).uleb(1);
  b.sleb(0).sleb(-1);
  std::vector<std::byte> bytes(lead);
  bytes.insert(bytes.end(), b.data().begin(), b.data().end());
  const section<word> sec{bytes, table_at};
  const auto h = parse_header(sec, placed::lsda(), fn, no_memory);
  REQUIRE(h.has_value());
  std::size_t visits = 0;
  const auto r = walk_actions(sec, *h, 1, [&](std::int64_t) {
    ++visits;
    return true;
  });
  CHECK(r.error_or(no_error) == error::limit);
  CHECK_EQ(visits, 64U); // max_actions, as a literal
  // A displacement before the section's start.
  vtr::unwind::testing::bytes back;
  back.u8(pe::omit).u8(pe::omit).u8(pe::uleb128).uleb(4).uleb(0).uleb(4).uleb(8).uleb(1);
  back.sleb(0).sleb(-1000);
  std::vector<std::byte> before(lead);
  before.insert(before.end(), back.data().begin(), back.data().end());
  const section<word> bsec{before, table_at};
  const auto bh = parse_header(bsec, placed::lsda(), fn, no_memory);
  REQUIRE(bh.has_value());
  CHECK(walk_actions(bsec, *bh, 1, [](std::int64_t) { return true; }).error_or(no_error) ==
        error::truncated);
}

TEST_CASE("lsda: a displacement whose sum overflows is refused") {
  // One call site with action 1, and a record whose next field is INT64_MAX: adding it to
  // the field's offset overflows a signed 64-bit integer (the fuzz preset's UBSan sees it).
  vtr::unwind::testing::bytes b;
  b.u8(pe::omit).u8(pe::omit).u8(pe::uleb128).uleb(4).uleb(0).uleb(4).uleb(8).uleb(1);
  b.sleb(0).sleb(INT64_MAX);
  std::vector<std::byte> bytes(lead);
  bytes.insert(bytes.end(), b.data().begin(), b.data().end());
  const section<word> sec{bytes, table_at};
  const auto h = parse_header(sec, placed::lsda(), fn, no_memory);
  REQUIRE(h.has_value());
  CHECK(walk_actions(sec, *h, 1, [](std::int64_t) { return true; }).error_or(no_error) ==
        error::truncated);
  // Negative displacements too: INT64_MIN from an offset past zero wraps below it.
  vtr::unwind::testing::bytes n;
  n.u8(pe::omit).u8(pe::omit).u8(pe::uleb128).uleb(4).uleb(0).uleb(4).uleb(8).uleb(1);
  n.sleb(0).sleb(INT64_MIN);
  std::vector<std::byte> neg(lead);
  neg.insert(neg.end(), n.data().begin(), n.data().end());
  const section<word> nsec{neg, table_at};
  const auto nh = parse_header(nsec, placed::lsda(), fn, no_memory);
  REQUIRE(nh.has_value());
  CHECK(walk_actions(nsec, *nh, 1, [](std::int64_t) { return true; }).error_or(no_error) ==
        error::truncated);
}

TEST_CASE("lsda: Arm's TARGET2 entries are pc-relative words of the image's pointer size") {
  // GCC and Clang on 32-bit Arm: encoding pcrel | absptr, each entry R_ARM_TARGET2, which
  // a bare-metal link resolves pc-relative (GNU ld's --target2=rel).
  using arm_word = std::uint32_t;
  constexpr arm_word at = 0x50000;
  lsda_spec arm = three_sites();
  arm.type_encoding = pe::pcrel | pe::absptr;
  arm.types = {at - 0x200, 0};
  const auto bytes = build_lsda<arm_word>(arm, at);
  const section<arm_word> sec{bytes, at};
  const bounded_memory<arm_word> none{};
  const auto h = parse_header(sec, at, arm_word{0x1000}, none);
  REQUIRE(h.has_value());
  CHECK_EQ(type_at(sec, *h, 1, none).value_or(1), at - 0x200);
  CHECK_EQ(type_at(sec, *h, 2, none).value_or(1), 0U);
}

TEST_CASE("lsda: type-table entries count back from the end; 0 is catch (...)") {
  const placed p(three_sites());
  const auto h = parse_header(p.view(), placed::lsda(), fn, no_memory);
  REQUIRE(h.has_value());
  CHECK_EQ(type_at(p.view(), *h, 1, no_memory).value_or(1), 0xaaaaU);
  CHECK_EQ(type_at(p.view(), *h, 2, no_memory).value_or(1), 0U);
  CHECK(type_at(p.view(), *h, 0, no_memory).error_or(no_error) == error::truncated);
  // Index 3 reads the four bytes before the table: inside the section, so allowed (they
  // are the actions); an index past the section's start is refused.
  CHECK(type_at(p.view(), *h, 1U << 20, no_memory).error_or(no_error) == error::truncated);

  // pc-relative entries, as a position-independent image has them.
  lsda_spec pcrel = three_sites();
  pcrel.type_encoding = pe::pcrel | pe::sdata4;
  pcrel.types = {table_at - 0x100, table_at + 0x1000, 0};
  const placed q(pcrel);
  const auto hq = parse_header(q.view(), placed::lsda(), fn, no_memory);
  REQUIRE(hq.has_value());
  CHECK_EQ(type_at(q.view(), *hq, 1, no_memory).value_or(1), table_at - 0x100);
  CHECK_EQ(type_at(q.view(), *hq, 2, no_memory).value_or(1), table_at + 0x1000);
  // catch (...): a zero entry is no address, pc-relative or not.
  CHECK_EQ(type_at(q.view(), *hq, 3, no_memory).value_or(1), 0U);
  // Indirect: the entry is the address of a cell holding the type-info's address, read
  // through the memory policy (here, a window that refuses it).
  lsda_spec indirect = pcrel;
  indirect.type_encoding = pe::pcrel | pe::indirect | pe::sdata4;
  const placed ind(indirect);
  const auto hi = parse_header(ind.view(), placed::lsda(), fn, no_memory);
  REQUIRE(hi.has_value());
  CHECK_EQ(type_at(ind.view(), *hi, 3, no_memory).value_or(1), 0U);
  CHECK(type_at(ind.view(), *hi, 1, no_memory).error_or(no_error) == error::memory);

  // No type table, or one in a variable-length encoding.
  lsda_spec none = three_sites();
  none.type_encoding = pe::omit;
  const placed n(none);
  const auto hn = parse_header(n.view(), placed::lsda(), fn, no_memory);
  REQUIRE(hn.has_value());
  CHECK(type_at(n.view(), *hn, 1, no_memory).error_or(no_error) == error::malformed);
  lsda_spec leb = three_sites();
  leb.type_encoding = pe::uleb128;
  leb.types = {};
  const placed l(leb);
  const auto hl = parse_header(l.view(), placed::lsda(), fn, no_memory);
  REQUIRE(hl.has_value());
  CHECK(type_at(l.view(), *hl, 1, no_memory).error_or(no_error) == error::unsupported);
}

TEST_CASE("lsda: an exception specification's types, empty, and bounded") {
  const placed p(lsda_spec{.sites = {{.start = 0, .length = 4, .landing_pad = 8, .chain = 0}},
                           .chains = {{-1}},
                           .types = {0x11, 0x22, 0x33},
                           .specs = {{3, 1}, {}}});
  const auto h = parse_header(p.view(), placed::lsda(), fn, no_memory);
  REQUIRE(h.has_value());
  std::vector<word> types;
  const auto collect = [&](word t) {
    types.push_back(t);
    return true;
  };
  REQUIRE(walk_spec(p.view(), *h, -1, no_memory, collect).has_value());
  REQUIRE(types.size() == 2U);
  CHECK_EQ(types[0], 0x33U);
  CHECK_EQ(types[1], 0x11U);
  // The second list starts after the first's three bytes (3, 1, 0): filter -4.
  types.clear();
  REQUIRE(walk_spec(p.view(), *h, -4, no_memory, collect).has_value());
  CHECK(types.empty());
  CHECK(walk_spec(p.view(), *h, -1000, no_memory, collect).error_or(no_error) == error::truncated);
  CHECK(walk_spec(p.view(), *h, 1, no_memory, collect).error_or(no_error) == error::malformed);
  CHECK(walk_spec(p.view(), *h, INT64_MIN, no_memory, collect).error_or(no_error) ==
        error::truncated);

  // A list longer than max_spec_types.
  std::vector<std::uint64_t> long_list(65, 1);
  const placed q(lsda_spec{.sites = {{.start = 0, .length = 4, .landing_pad = 8, .chain = 0}},
                           .chains = {{-1}},
                           .types = {0x11},
                           .specs = {long_list}});
  const auto hq = parse_header(q.view(), placed::lsda(), fn, no_memory);
  REQUIRE(hq.has_value());
  std::size_t count = 0;
  CHECK(walk_spec(q.view(), *hq, -1, no_memory, [&](word) {
          ++count;
          return true;
        }).error_or(no_error) == error::limit);
  CHECK_EQ(count, 64U); // max_spec_types, as a literal
  // Exactly max_spec_types is accepted.
  std::vector<std::uint64_t> full(64, 1);
  const placed r(lsda_spec{.sites = {{.start = 0, .length = 4, .landing_pad = 8, .chain = 0}},
                           .chains = {{-1}},
                           .types = {0x11},
                           .specs = {full}});
  const auto hr = parse_header(r.view(), placed::lsda(), fn, no_memory);
  REQUIRE(hr.has_value());
  CHECK(walk_spec(r.view(), *hr, -1, no_memory, [](word) { return true; }).has_value());
}

TEST_CASE("lsda: every truncation of a table fails cleanly, and one outside is refused") {
  lsda_spec spec = three_sites();
  spec.landing_base = true;
  const placed full(spec);
  for (std::size_t n = lead; n < full.bytes.size(); ++n) {
    // An exact-size copy, so a read past it is a sanitizer report.
    const std::vector<std::byte> cut(full.bytes.begin(),
                                     full.bytes.begin() + static_cast<std::ptrdiff_t>(n));
    const section<word> sec{cut, table_at};
    const auto h = parse_header(sec, placed::lsda(), fn, no_memory);
    if (!h) {
      continue;
    }
    for (word ip = fn; ip < fn + 0x48; ip += 4) {
      const auto site = find_call_site(sec, *h, fn, ip, no_memory);
      if (site && *site && (*site)->action != 0) {
        (void)walk_actions(sec, *h, (*site)->action, [](std::int64_t) { return true; });
      }
    }
    (void)type_at(sec, *h, 1, no_memory);
  }
  CHECK(parse_header(full.view(), table_at - 1, fn, no_memory).error_or(no_error) ==
        error::truncated);
  CHECK(parse_header(full.view(), table_at + full.bytes.size(), fn, no_memory).error_or(no_error) ==
        error::truncated);
  // A call-site table longer than the section.
  vtr::unwind::testing::bytes b;
  b.u8(pe::omit).u8(pe::omit).u8(pe::uleb128).uleb(200);
  const section<word> sec{b.data(), table_at};
  CHECK(parse_header(sec, table_at, fn, no_memory).error_or(no_error) == error::truncated);
  // A type table whose end lies past the section.
  vtr::unwind::testing::bytes t;
  t.u8(pe::omit).u8(pe::udata4).uleb(200).u8(pe::uleb128).uleb(0);
  const section<word> tsec{t.data(), table_at};
  CHECK(parse_header(tsec, table_at, fn, no_memory).error_or(no_error) == error::truncated);
}
