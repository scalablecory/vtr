// The .eh_frame records and the FDE search: LEB128 and DW_EH_PE pointers, CIE and FDE
// parsing with every augmentation taken, and every malformed, truncated or unsupported
// form refused (LSB 5.0, sections 10.5 and 10.6; DWARF 5, section 6.4.1).
#include <array>
#include <cstdint>

#include <vtr/testing/testing.hpp>
#include <vtr/unwind/cfi.hpp>
#include <vtr/unwind/table.hpp>
#include <vtr/unwind/testing/builder.hpp>

using namespace vtr::unwind;
using vtr::unwind::testing::bytes;
using vtr::unwind::testing::cie_spec;
using vtr::unwind::testing::eh_frame;
using vtr::unwind::testing::no_error;

namespace {

using word = std::uint64_t;
constexpr word frame_at = 0x10000;
const bounded_memory<word> no_memory{};

section<word> view(const bytes& b, word address = frame_at) {
  return {std::span<const std::byte>(b.data()), address};
}

} // namespace

TEST_CASE("leb128: values, the 64-bit limit and overlong forms") {
  bytes b{0xe5, 0x8e, 0x26, 0x7f, 0x80, 0x7f};
  reader<word> in(view(b), 0, b.size());
  CHECK_EQ(in.uleb(), 624485U);
  CHECK_EQ(in.sleb(), -1);
  CHECK_EQ(in.sleb(), -128);
  CHECK(!in.failed());

  bytes max;
  max.uleb(~std::uint64_t{0}).sleb(INT64_MIN);
  reader<word> big(view(max), 0, max.size());
  CHECK_EQ(big.uleb(), ~std::uint64_t{0});
  CHECK_EQ(big.sleb(), INT64_MIN);
  CHECK(!big.failed());

  bytes over{0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x02}; // bit 64 set
  reader<word> o(view(over), 0, over.size());
  (void)o.uleb();
  CHECK(o.failed() && o.failure() == error::malformed);

  bytes eleven{0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x00};
  reader<word> e(view(eleven), 0, eleven.size());
  (void)e.uleb();
  CHECK(e.failed() && e.failure() == error::malformed);

  bytes sover{0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x01}; // past int64
  reader<word> s(view(sover), 0, sover.size());
  (void)s.sleb();
  CHECK(s.failed() && s.failure() == error::malformed);

  bytes cut{0x80};
  reader<word> c(view(cut), 0, cut.size());
  (void)c.uleb();
  CHECK(c.failed() && c.failure() == error::truncated);
}

TEST_CASE("pointers: every format, pc-relative, data-relative and indirect") {
  bytes b;
  b.u16(0xfffe).u32(0xfffffff0U).sleb(-3).uleb(300).u64(0x1122334455667788ULL);
  reader<word> in(view(b), 0, b.size());
  CHECK_EQ(in.pointer(pe::sdata2, no_memory), static_cast<word>(-2));
  CHECK_EQ(in.pointer(pe::pcrel | pe::sdata4, no_memory), frame_at + 2 - 16);
  CHECK_EQ(in.pointer(pe::datarel | pe::sleb128, no_memory, word{0x5000}), 0x5000U - 3);
  CHECK_EQ(in.pointer(pe::uleb128, no_memory), 300U);
  CHECK_EQ(in.pointer(pe::absptr, no_memory), 0x1122334455667788ULL);
  CHECK(!in.failed());

  // An indirect pointer is loaded through the memory policy.
  vtr::unwind::testing::stack_image<word> got(0x9000, 2);
  got.store(0x9008, 0xabcdef);
  bytes ind;
  ind.u64(0x9008);
  reader<word> i(view(ind), 0, ind.size());
  CHECK_EQ(i.pointer(pe::indirect | pe::udata8, got.memory()), 0xabcdefU);
  reader<word> refused(view(ind), 0, ind.size());
  (void)refused.pointer(pe::indirect | pe::udata8, no_memory);
  CHECK(refused.failed() && refused.failure() == error::memory);
  // A load that starts inside the window and runs past its end is refused.
  CHECK(!got.memory().load(0x900c, 8).has_value());
  CHECK_EQ(*got.memory().load(0x9008, 8), 0xabcdefU);
}

TEST_CASE("pointers: omit, data-relative without a base and text-relative are refused") {
  bytes b;
  b.u32(1).u32(1).u32(1).u32(1);
  reader<word> omit(view(b), 0, b.size());
  (void)omit.pointer(pe::omit, no_memory);
  CHECK(omit.failure() == error::malformed);
  reader<word> datarel(view(b), 0, b.size());
  (void)datarel.pointer(pe::datarel | pe::udata4, no_memory);
  CHECK(datarel.failure() == error::unsupported);
  reader<word> textrel(view(b), 0, b.size());
  (void)textrel.pointer(0x20 | pe::udata4, no_memory);
  CHECK(textrel.failure() == error::unsupported);
  reader<word> format(view(b), 0, b.size());
  (void)format.pointer(0x05, no_memory);
  CHECK(format.failure() == error::unsupported);
  reader<word> cut(view(b), 14, b.size());
  (void)cut.pointer(pe::udata4, no_memory);
  CHECK(cut.failure() == error::truncated);
}

TEST_CASE("records: the terminator, the extended length and lengths that do not fit") {
  bytes b;
  b.u32(0xffffffffU).u64(8).u32(0).u32(0xaa); // an extended-length CIE
  b.u32(0);                                   // the terminator
  const auto ext = read_record(view(b), 0);
  REQUIRE(ext.has_value());
  CHECK_EQ(ext->id, 0U);
  CHECK_EQ(ext->body, 16U);
  CHECK_EQ(ext->end, 20U);
  const auto end = read_record(view(b), 20);
  REQUIRE(end.has_value());
  CHECK(end->terminator);

  bytes short_length;
  short_length.u32(3).u32(0);
  CHECK(read_record(view(short_length), 0).error_or(no_error) == error::malformed);
  bytes past;
  past.u32(100).u32(0);
  CHECK(read_record(view(past), 0).error_or(no_error) == error::truncated);
  bytes half;
  half.u16(0);
  CHECK(read_record(view(half), 0).error_or(no_error) == error::truncated);
  bytes huge;
  huge.u32(0xffffffffU).u64(~std::uint64_t{0});
  CHECK(read_record(view(huge), 0).error_or(no_error) == error::truncated);
}

TEST_CASE("cie: the fields and every augmentation taken") {
  eh_frame<word> f(frame_at);
  cie_spec spec{.code_alignment = 4,
                .data_alignment = -8,
                .return_column = 30,
                .pcrel = true,
                .signal_frame = true,
                .personality = 0x4242,
                .lsda = true,
                .instructions = bytes{0x0c, 31, 0}};
  const auto at = f.cie(spec);
  const auto c = parse_cie(f.view(), at, no_memory);
  REQUIRE(c.has_value());
  CHECK_EQ(c->code_alignment, 4U);
  CHECK_EQ(c->data_alignment, -8);
  CHECK_EQ(c->return_column, 30U);
  CHECK_EQ(c->personality, 0x4242U);
  CHECK_EQ(c->lsda_encoding, pe::absptr);
  CHECK_EQ(c->fde_encoding, pe::pcrel | pe::sdata4);
  CHECK(c->signal_frame);
  CHECK(c->augmented);
  CHECK_EQ(c->end - c->instructions, 3U);
}

TEST_CASE("cie: versions 3 and 4, B and G augmentations") {
  bytes v3;
  v3.u32(0).u8(3).str("zRBG").uleb(1).sleb(-4).uleb(300).uleb(1).u8(pe::udata4);
  bytes rec;
  rec.u32(v3.size()).append(v3);
  const auto c3 = parse_cie(view(rec), 0, no_memory);
  REQUIRE(c3.has_value());
  CHECK_EQ(c3->return_column, 300U);
  CHECK_EQ(c3->fde_encoding, pe::udata4);

  bytes v4;
  v4.u32(0).u8(4).str("").u8(8).u8(0).uleb(1).sleb(-8).uleb(16);
  bytes rec4;
  rec4.u32(v4.size()).append(v4);
  CHECK(parse_cie(view(rec4), 0, no_memory).has_value());

  bytes v4_32;
  v4_32.u32(0).u8(4).str("").u8(4).u8(0).uleb(1).sleb(-8).uleb(16);
  bytes rec4_32;
  rec4_32.u32(v4_32.size()).append(v4_32);
  CHECK(parse_cie(view(rec4_32), 0, no_memory).error_or(no_error) == error::unsupported);
}

TEST_CASE("cie: unknown versions and augmentations are refused") {
  const auto one = [](const bytes& body) {
    bytes rec;
    rec.u32(body.size()).append(body);
    return parse_cie(view(rec), 0, no_memory);
  };
  bytes v2;
  v2.u32(0).u8(2).str("").uleb(1).sleb(-8).u8(16);
  CHECK(one(v2).error_or(no_error) == error::unsupported);
  bytes unknown;
  unknown.u32(0).u8(1).str("zX").uleb(1).sleb(-8).u8(16).uleb(0);
  CHECK(one(unknown).error_or(no_error) == error::unsupported);
  bytes eh; // "eh" (no "z"): the record's layout is unknown
  eh.u32(0).u8(1).str("eh").uleb(1).sleb(-8).u8(16);
  CHECK(one(eh).error_or(no_error) == error::unsupported);
  bytes long_aug;
  long_aug.u32(0).u8(1).str("zPLRSBGx").uleb(1).sleb(-8).u8(16);
  CHECK(one(long_aug).error_or(no_error) == error::unsupported);
  bytes overrun; // "zR" whose data length runs past the record
  overrun.u32(0).u8(1).str("zR").uleb(1).sleb(-8).u8(16).uleb(9).u8(0x1b);
  CHECK(one(overrun).error_or(no_error) == error::malformed);
  bytes short_data; // "zP" with a one-byte data block: the pointer does not fit
  short_data.u32(0).u8(1).str("zP").uleb(1).sleb(-8).u8(16).uleb(1).u8(pe::absptr).u32(0);
  CHECK(one(short_data).error_or(no_error) == error::malformed);
  bytes fde_id;
  fde_id.u32(4).u8(1).str("").uleb(1).sleb(-8).u8(16);
  CHECK(one(fde_id).error_or(no_error) == error::malformed);
  bytes cut;
  cut.u32(0).u8(1).str("");
  CHECK(one(cut).error_or(no_error) == error::truncated);
}

TEST_CASE("fde: the range, the LSDA, and the CIE it points back to") {
  eh_frame<word> f(frame_at);
  const auto pc = f.cie({.lsda = true});
  const auto abs = f.cie({.pcrel = false});
  const auto a = f.fde(pc, 0x401000, 0x80, bytes{0x41}, 0x777000);
  const auto b = f.fde(abs, 0x402000, 0x10, bytes{});
  const auto pa = parse_fde(f.view(), a, no_memory);
  REQUIRE(pa.has_value());
  CHECK_EQ(pa->pc_begin, 0x401000U);
  CHECK_EQ(pa->pc_end, 0x401080U);
  CHECK_EQ(pa->lsda, 0x777000U);
  CHECK_EQ(pa->common.offset, pc);
  CHECK_EQ(pa->end - pa->instructions, 1U);
  const auto pb = parse_fde(f.view(), b, no_memory);
  REQUIRE(pb.has_value());
  CHECK_EQ(pb->pc_begin, 0x402000U);
  CHECK_EQ(pb->pc_end, 0x402010U);
  CHECK_EQ(pb->lsda, 0U);
}

TEST_CASE("fde: a CIE pointer outside the section or at an FDE, and an overflowing range") {
  eh_frame<word> f(frame_at);
  const auto c = f.cie({.pcrel = false});
  const auto first = f.fde(c, 0x1000, 0x10, bytes{});
  const auto second = f.fde(c, 0x2000, 0x10, bytes{});
  auto& raw = f.raw();
  // Point the second FDE's CIE pointer at the first FDE.
  raw.patch32(second + 4, static_cast<std::uint32_t>(second + 4 - first));
  CHECK(parse_fde(f.view(), second, no_memory).error_or(no_error) == error::malformed);
  // Before the section's start.
  raw.patch32(second + 4, static_cast<std::uint32_t>(second + 4 + 1));
  CHECK(parse_fde(f.view(), second, no_memory).error_or(no_error) == error::malformed);
  // A CIE is not an FDE.
  CHECK(parse_fde(f.view(), c, no_memory).error_or(no_error) == error::malformed);

  eh_frame<word> wrap(frame_at);
  const auto wc = wrap.cie({.pcrel = false});
  const auto wf = wrap.fde(wc, ~word{0} - 4, 0x10, bytes{});
  CHECK(parse_fde(wrap.view(), wf, no_memory).error_or(no_error) == error::malformed);
}

TEST_CASE("fde: an augmentation length past the record is refused") {
  eh_frame<word> f(frame_at);
  const auto c = f.cie({});
  const auto at = f.fde(c, 0x1000, 0x10, bytes{});
  // The FDE: length, CIE pointer, begin, range, then the augmentation length.
  f.raw().data()[at + 16] = std::byte{0x7f};
  CHECK(parse_fde(f.view(), at, no_memory).error_or(no_error) == error::malformed);
}

namespace {

// Three FDEs out of address order, with a gap between the second and the third.
struct three_functions {
  static constexpr word hdr_at = 0x8000;
  eh_frame<word> frame{frame_at};
  bytes hdr;
  three_functions() {
    const auto c = frame.cie({});
    frame.fde(c, 0x3000, 0x100, bytes{});
    frame.fde(c, 0x1000, 0x100, bytes{});
    frame.fde(c, 0x1100, 0x80, bytes{});
    frame.terminate();
    hdr = frame.search_table(hdr_at);
  }
  [[nodiscard]] tables<word> with_table() const { return {view(hdr, hdr_at), frame.view()}; }
  [[nodiscard]] tables<word> without_table() const { return {{}, frame.view()}; }
};

} // namespace

TEST_CASE("search: the table and the scan find the FDE covering a pc") {
  const three_functions t;
  for (const auto& tabs : {t.with_table(), t.without_table()}) {
    CHECK_EQ(find_fde(tabs, word{0x1000}, no_memory)->pc_begin, 0x1000U);
    CHECK_EQ(find_fde(tabs, word{0x10ff}, no_memory)->pc_begin, 0x1000U);
    CHECK_EQ(find_fde(tabs, word{0x1100}, no_memory)->pc_begin, 0x1100U);
    CHECK_EQ(find_fde(tabs, word{0x117f}, no_memory)->pc_begin, 0x1100U);
    CHECK_EQ(find_fde(tabs, word{0x30ff}, no_memory)->pc_begin, 0x3000U);
    CHECK(find_fde(tabs, word{0x0fff}, no_memory).error_or(no_error) == error::no_entry);
    CHECK(find_fde(tabs, word{0x1180}, no_memory).error_or(no_error) == error::no_entry); // the gap
    CHECK(find_fde(tabs, word{0x3100}, no_memory).error_or(no_error) == error::no_entry);
  }
}

TEST_CASE("search: a table whose count does not fit, or that points outside .eh_frame") {
  three_functions t;
  t.hdr.patch32(8, 1000);
  CHECK(find_fde(t.with_table(), word{0x1000}, no_memory).error_or(no_error) == error::truncated);
  three_functions u;
  // The first sorted entry (0x1000) names an FDE far outside .eh_frame.
  u.hdr.patch32(16, 0x7fff0000U);
  CHECK(find_fde(u.with_table(), word{0x1000}, no_memory).error_or(no_error) == error::malformed);
  three_functions v;
  v.hdr.data()[0] = std::byte{2};
  CHECK(find_fde(v.with_table(), word{0x1000}, no_memory).error_or(no_error) == error::unsupported);
}

TEST_CASE("search: a table in another encoding falls back to the scan") {
  three_functions t;
  t.hdr.data()[3] = std::byte{pe::uleb128};
  CHECK_EQ(find_fde(t.with_table(), word{0x1100}, no_memory)->pc_begin, 0x1100U);
}

TEST_CASE("search: the scan stops at a broken record") {
  eh_frame<word> f(frame_at);
  const auto c = f.cie({});
  f.fde(c, 0x1000, 0x10, bytes{});
  f.raw().u32(0x1000); // a length past the section
  CHECK(find_fde(tables<word>{{}, f.view()}, word{0x2000}, no_memory).error_or(no_error) ==
        error::truncated);
  CHECK_EQ(find_fde(tables<word>{{}, f.view()}, word{0x1000}, no_memory)->pc_begin, 0x1000U);
}

TEST_CASE("32-bit tables: words wrap at 32 bits") {
  eh_frame<std::uint32_t> f(0x80001000U);
  const auto c = f.cie({.return_column = 1});
  const auto at = f.fde(c, 0x80000000U, 0x40, bytes{});
  const auto p = parse_fde(f.view(), at, bounded_memory<std::uint32_t>{});
  REQUIRE(p.has_value());
  CHECK_EQ(p->pc_begin, 0x80000000U);
  CHECK_EQ(p->pc_end, 0x80000040U);
}
