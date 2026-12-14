// The personality routine's decision (personality.hpp) over hand-written LSDAs, with a
// scripted matcher standing in for type-info comparison: a typed catch clause, catch
// (...), the order of clauses, cleanups, a call with no landing pad, a pc in no call
// site (terminate), exception specifications, foreign exceptions and forced unwinds.
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include <vtr/cxxabi/personality.hpp>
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

namespace {

using word = std::uint64_t;
constexpr word table_at = 0x50000;
constexpr word fn = 0x401000;
constexpr word type_a = 0xa000; // two type-infos
constexpr word type_b = 0xb000;
const bounded_memory<word> no_memory{};

// A matcher that catches the types it lists, for a native exception (or none, for a
// foreign one).
struct scripted {
  explicit scripted(std::vector<word> by = {}, bool native_exception = true)
      : is_native(native_exception), caught_by(std::move(by)) {}
  bool is_native;
  std::vector<word> caught_by;
  std::vector<word> asked;
  [[nodiscard]] bool native() const { return is_native; }
  bool catches(word type) {
    asked.push_back(type);
    for (const word t : caught_by) {
      if (t == type) {
        return true;
      }
    }
    return false;
  }
};

// Call sites: [0x10, 0x20) chain 0, [0x20, 0x30) chain 1, [0x30, 0x40) chain 2,
// [0x40, 0x50) a cleanup with no chain, [0x50, 0x60) no landing pad,
// [0x60, 0x70) chain 3, [0x70, 0x80) chain 4. Each pad is at the site's start + 0x100.
// Types: 1 = a, 2 = b, 3 = catch (...). Specifications: 1 = {a}, 2 = {}.
lsda_spec table() {
  return lsda_spec{.sites = {{.start = 0x10, .length = 0x10, .landing_pad = 0x110, .chain = 0},
                             {.start = 0x20, .length = 0x10, .landing_pad = 0x120, .chain = 1},
                             {.start = 0x30, .length = 0x10, .landing_pad = 0x130, .chain = 2},
                             {.start = 0x40, .length = 0x10, .landing_pad = 0x140, .chain = -1},
                             {.start = 0x50, .length = 0x10, .landing_pad = 0, .chain = -1},
                             {.start = 0x60, .length = 0x10, .landing_pad = 0x160, .chain = 3},
                             {.start = 0x70, .length = 0x10, .landing_pad = 0x170, .chain = 4}},
                   .chains = {{1, 2},  // catch (a), catch (b)
                              {2, 0},  // catch (b), then a cleanup
                              {3},     // catch (...)
                              {-1, 0}, // throw(a) specification, then a cleanup
                              {-2}},   // an empty specification
                   .types = {type_a, type_b, 0},
                   .specs = {{1}, {}}};
}

struct fixture {
  std::vector<std::byte> bytes = build_lsda<word>(table(), table_at);
  [[nodiscard]] section<word> view() const { return {bytes, table_at}; }
  decision<word> at(word offset, scripted& m, bool catches = true) const {
    const auto d = decide(view(), table_at, fn, fn + offset, catches, m, no_memory);
    REQUIRE(d.has_value());
    return *d;
  }
};

} // namespace

TEST_CASE("personality: a typed catch clause takes what its type catches") {
  const fixture f;
  scripted m({type_b});
  const auto d = f.at(0x14, m);
  CHECK(d.what == found::handler);
  CHECK_EQ(d.switch_value, 2);
  CHECK_EQ(d.landing_pad, fn + 0x110);
  REQUIRE(m.asked.size() == 2U);
  CHECK_EQ(m.asked[0], type_a);
  CHECK_EQ(m.asked[1], type_b);
}

TEST_CASE("personality: the first clause that catches wins") {
  const fixture f;
  scripted m({type_a, type_b});
  const auto d = f.at(0x10, m);
  CHECK(d.what == found::handler);
  CHECK_EQ(d.switch_value, 1);
  CHECK_EQ(m.asked.size(), 1U);
}

TEST_CASE("personality: no clause catches: the cleanup, or nothing") {
  const fixture f;
  scripted m;
  const auto with_cleanup = f.at(0x2f, m);
  CHECK(with_cleanup.what == found::cleanup);
  CHECK_EQ(with_cleanup.switch_value, 0);
  CHECK_EQ(with_cleanup.landing_pad, fn + 0x120);
  CHECK(f.at(0x10, m).what == found::nothing); // catch (a), catch (b): neither
}

TEST_CASE("personality: catch (...) takes a native and a foreign exception") {
  const fixture f;
  scripted native;
  const auto d = f.at(0x30, native);
  CHECK(d.what == found::handler);
  CHECK_EQ(d.switch_value, 3);
  CHECK(native.asked.empty()); // no type to compare
  scripted foreign({}, false);
  CHECK(f.at(0x30, foreign).what == found::handler);
  // A foreign exception is never offered to a typed clause.
  scripted foreign_typed({type_a, type_b}, false);
  CHECK(f.at(0x10, foreign_typed).what == found::nothing);
  CHECK(foreign_typed.asked.empty());
}

TEST_CASE("personality: a call site with no action is a cleanup; with no pad, nothing") {
  const fixture f;
  scripted m;
  const auto d = f.at(0x48, m);
  CHECK(d.what == found::cleanup);
  CHECK_EQ(d.landing_pad, fn + 0x140);
  CHECK(f.at(0x50, m).what == found::nothing);
  CHECK(f.at(0x5f, m).what == found::nothing);
}

TEST_CASE("personality: a pc in no call site must not throw: terminate") {
  const fixture f;
  scripted m;
  CHECK(f.at(0x0f, m).what == found::terminate);
  CHECK(f.at(0x80, m).what == found::terminate);
  CHECK(f.at(0x0, m).what == found::terminate);
}

TEST_CASE("personality: an exception specification takes what it does not list") {
  const fixture f;
  scripted listed({type_a});
  CHECK(f.at(0x60, listed).what == found::cleanup); // throw(a) lets a through
  scripted unlisted({type_b});
  const auto d = f.at(0x60, unlisted);
  CHECK(d.what == found::handler);
  CHECK(d.switch_value < 0);
  CHECK_EQ(d.landing_pad, fn + 0x160);
  // A foreign exception breaks any specification: no type is asked about it.
  scripted foreign({type_a}, false);
  CHECK(f.at(0x60, foreign).what == found::handler);
  CHECK(foreign.asked.empty());
  scripted any({type_a, type_b});
  CHECK(f.at(0x70, any).what == found::handler); // throw(): nothing passes
}

TEST_CASE("personality: a zero type in a specification lists every type") {
  lsda_spec spec = table();
  spec.specs = {{3}}; // type 3 is the catch-all entry
  const auto bytes = build_lsda<word>(spec, table_at);
  const section<word> sec{bytes, table_at};
  scripted m;
  const auto d = decide(sec, table_at, fn, fn + 0x60, true, m, no_memory);
  REQUIRE(d.has_value());
  CHECK(d->what == found::cleanup); // let through: the cleanup after it runs
  CHECK(m.asked.empty());           // the matcher never sees a null type
}

TEST_CASE("personality: a forced unwind runs cleanups and catch (...), no typed handler") {
  const fixture f;
  scripted m({type_a, type_b});
  CHECK(f.at(0x10, m, false).what == found::nothing);
  CHECK(f.at(0x20, m, false).what == found::cleanup);
  CHECK(f.at(0x60, m, false).what == found::cleanup); // the specification passed over
  CHECK(f.at(0x70, m, false).what == found::nothing);
  CHECK(m.asked.empty());
  const auto all = f.at(0x30, m, false); // catch (...) takes it, to rethrow
  CHECK(all.what == found::handler);
  CHECK_EQ(all.switch_value, 3);
}

TEST_CASE("personality: a table failure is an error, not a decision") {
  // A chain naming type 100, past the section's start.
  lsda_spec bad = table();
  bad.chains[0] = {100};
  bad.types = {type_a};
  const auto bytes = build_lsda<word>(bad, table_at);
  const section<word> sec{bytes, table_at};
  scripted m;
  CHECK(decide(sec, table_at, fn, fn + 0x10, true, m, no_memory).error_or(no_error) ==
        error::truncated);
  // A forced unwind reads the type too (is it catch (...)?).
  CHECK(decide(sec, table_at, fn, fn + 0x10, false, m, no_memory).error_or(no_error) ==
        error::truncated);
  // An LSDA outside the section.
  CHECK(decide(sec, table_at - 4, fn, fn + 0x10, true, m, no_memory).error_or(no_error) ==
        error::truncated);
  // A specification past the section's end (a filter no spec entry names is written
  // as it is).
  lsda_spec bad_spec = table();
  bad_spec.chains[3] = {-500};
  const auto spec_bytes = build_lsda<word>(bad_spec, table_at);
  const section<word> spec_sec{spec_bytes, table_at};
  scripted native;
  CHECK(decide(spec_sec, table_at, fn, fn + 0x60, true, native, no_memory).error_or(no_error) ==
        error::truncated);
}

TEST_CASE("personality: the EHABI's requests map to the Itanium actions of one decision") {
  namespace state = vtr::unwind::ehabi::state;
  namespace action = vtr::unwind::action;
  using kind = ehabi_request::kind;
  constexpr std::uintptr_t barrier = 0x2000;
  const auto search = ehabi_actions(state::virtual_unwind_frame, 0, 0x1000);
  CHECK(search.what == kind::decide);
  CHECK_EQ(search.actions, action::search_phase);
  // A backtrace's request (a forced search) only leaves the frame.
  CHECK(ehabi_actions(state::virtual_unwind_frame | state::force_unwind, 0, 0x1000).what ==
        kind::unwind);
  const auto below = ehabi_actions(state::unwind_frame_starting, barrier, 0x1000);
  CHECK(below.what == kind::decide);
  CHECK_EQ(below.actions, action::cleanup_phase);
  const auto handler = ehabi_actions(state::unwind_frame_starting, barrier, barrier);
  CHECK_EQ(handler.actions, action::cleanup_phase | action::handler_frame);
  // A forced unwind has no handler frame, whatever barrier_cache holds.
  const auto forced =
      ehabi_actions(state::unwind_frame_starting | state::force_unwind, barrier, barrier);
  CHECK_EQ(forced.actions, action::cleanup_phase | action::force_unwind);
  CHECK(ehabi_actions(state::unwind_frame_resume, barrier, 0x1000).what == kind::unwind);
  CHECK(ehabi_actions(state::unwind_frame_resume | state::force_unwind, 0, 0).what == kind::unwind);
  CHECK(ehabi_actions(3, barrier, 0x1000).what == kind::invalid);
}
