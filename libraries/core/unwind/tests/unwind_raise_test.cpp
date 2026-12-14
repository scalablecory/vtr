// Two-phase raise, resume, forced unwind and backtrace (Itanium C++ ABI, section 1.6)
// over a hand-written stack of four frames on the host's architecture, with a test
// personality routine that records each call and answers as the case scripts it.
#include <array>
#include <cstdint>
#include <vector>

#include <vtr/testing/testing.hpp>
#include <vtr/unwind/raise.hpp>
#include <vtr/unwind/testing/builder.hpp>

using namespace vtr::unwind;
using vtr::unwind::testing::bytes;
using vtr::unwind::testing::cie_spec;
using vtr::unwind::testing::eh_frame;
using vtr::unwind::testing::no_error;
using vtr::unwind::testing::stack_image;

namespace {

using word = native_arch::word;
constexpr word w = sizeof(word);
constexpr std::array<word, 4> functions{0x401000, 0x402000, 0x403000, 0x404000};
constexpr word stack_base = 0x7000;
constexpr word landing = 0x80; // a landing pad's offset in its function
constexpr word args_size = 2 * w;

// What the personality answers in one frame and phase.
struct script {
  std::array<reason, 4> search{reason::continue_unwind, reason::continue_unwind,
                               reason::continue_unwind, reason::continue_unwind};
  std::array<reason, 4> cleanup{reason::continue_unwind, reason::continue_unwind,
                                reason::continue_unwind, reason::continue_unwind};
};

struct call {
  std::size_t frame;
  int actions;
  word cfa;
};

script answers;
std::vector<call> calls;

std::size_t frame_of(const context& frame) {
  for (std::size_t i = 0; i < functions.size(); ++i) {
    if (frame.region_start == functions[i]) {
      return i;
    }
  }
  return functions.size();
}

reason personality(int version, int actions, std::uint64_t /*exception_class*/,
                   exception_header* /*exception*/, context* frame) {
  if (version != 1) {
    return reason::fatal_phase1_error;
  }
  const std::size_t i = frame_of(*frame);
  calls.push_back({i, actions, frame->cfa});
  const reason r =
      (actions & action::search_phase) != 0 ? answers.search.at(i) : answers.cleanup.at(i);
  if (r == reason::install_context) {
    frame->regs.pc = functions.at(i) + landing;
    frame->regs.value[native_arch::exception_data[0]] = 0xe0;
    frame->regs.value[native_arch::exception_data[1]] = 1;
  }
  return r;
}

// Four frames: 0 (innermost) to 3 (outermost, no personality, return address undefined).
// Each frame's CFA is its sp + 2 words, its return address at CFA - 1 word; frame 1 has
// pushed `args_size` bytes of arguments at its call.
struct four_frames {
  eh_frame<word> frame{0x20000};
  stack_image<word> stack{stack_base, 32};
  registers<native_arch> start;

  // `untracked_in`: the frame whose FDE saves a register the descriptor does not track
  // (DWARF 100, which no architecture here tracks), or none.
  explicit four_frames(std::size_t untracked_in = 4) {
    const auto extra = [&](std::size_t i, bytes program) {
      if (i == untracked_in) {
        program.u8(0x05).uleb(100).uleb(3); // offset_extended: saved at CFA + 3 * data_align
      }
      return program;
    };
    bytes program;
    program.u8(0x0c).uleb(native_arch::stack_pointer).uleb(2 * w);
    program.u8(0x80 | native_arch::return_address).uleb(1);
    const cie_spec with{.data_alignment = -static_cast<std::int64_t>(w),
                        .return_column = native_arch::return_address,
                        .personality = reinterpret_cast<std::uintptr_t>(&personality),
                        .lsda = true,
                        .instructions = program};
    cie_spec without = with;
    without.personality = 0;
    without.lsda = false;
    const auto p = frame.cie(with);
    const auto n = frame.cie(without);
    frame.fde(p, functions[0], 0x100, extra(0, bytes{}), 0x9000);
    frame.fde(p, functions[1], 0x100, extra(1, bytes().u8(0x2e).uleb(args_size)), 0x9100);
    frame.fde(p, functions[2], 0x100, extra(2, bytes{}), 0x9200);
    frame.fde(n, functions[3], 0x100, bytes().u8(0x07).uleb(native_arch::return_address));
    frame.terminate();
    // Frame i stands at sp = base + 2 words * i; its return address is into frame i+1.
    for (std::size_t i = 0; i < 3; ++i) {
      stack.store(sp(i) + w, functions[i + 1] + 0x10);
    }
    start.pc = functions[0] + 4;
    start.value[native_arch::stack_pointer] = sp(0);
  }
  static constexpr word sp(std::size_t i) { return stack_base + 2 * w * i; }
  [[nodiscard]] tables<word> tabs() const { return {{}, frame.view()}; }
};

void reset(const script& s) {
  answers = s;
  calls.clear();
}

} // namespace

TEST_CASE("raise: the search phase finds the handler, the cleanup phase installs a cleanup") {
  script s;
  s.search[2] = reason::handler_found;
  s.cleanup[1] = reason::install_context;
  reset(s);
  const four_frames f;
  const auto tabs = f.tabs();
  const auto memory = f.stack.memory();
  const engine e(tabs, memory);
  exception_header ex{.exception_class = 0x1234};
  const outcome out = e.raise(&ex, f.start);
  REQUIRE(out.code == reason::install_context);
  CHECK_EQ(ex.private_1, 0U);
  CHECK_EQ(ex.private_2, four_frames::sp(2) + 2 * w); // the handler frame's CFA
  REQUIRE(calls.size() == 5U);
  CHECK_EQ(calls[0].frame, 0U);
  CHECK_EQ(calls[0].actions, action::search_phase);
  CHECK_EQ(calls[2].frame, 2U);
  CHECK_EQ(calls[3].frame, 0U);
  CHECK_EQ(calls[3].actions, action::cleanup_phase);
  CHECK_EQ(calls[4].frame, 1U);
  CHECK_EQ(calls[4].actions, action::cleanup_phase);
  CHECK_EQ(out.install.pc, functions[1] + landing);
  CHECK_EQ(out.install.value[native_arch::stack_pointer], four_frames::sp(1) + args_size);
  CHECK_EQ(out.install.value[native_arch::exception_data[0]], 0xe0U);
}

TEST_CASE("raise: resume from a landing pad goes on to the handler frame") {
  script s;
  s.cleanup[2] = reason::install_context;
  reset(s);
  const four_frames f;
  const auto tabs = f.tabs();
  const auto memory = f.stack.memory();
  const engine e(tabs, memory);
  exception_header ex{.private_2 = four_frames::sp(2) + 2 * w};
  registers<native_arch> pad = f.start;
  pad.pc = functions[1] + landing + 4;
  pad.value[native_arch::stack_pointer] = four_frames::sp(1);
  const outcome out = e.resume(&ex, pad);
  REQUIRE(out.code == reason::install_context);
  REQUIRE(calls.size() == 2U);
  CHECK_EQ(calls[0].frame, 1U);
  CHECK_EQ(calls[0].actions, action::cleanup_phase);
  CHECK_EQ(calls[1].frame, 2U);
  CHECK_EQ(calls[1].actions, action::cleanup_phase | action::handler_frame);
  CHECK_EQ(out.install.pc, functions[2] + landing);
}

TEST_CASE("raise: installing past a frame that saved an untracked register is fatal") {
  script s;
  s.search[2] = reason::handler_found;
  s.cleanup[2] = reason::install_context;
  reset(s);
  const four_frames f(1);
  const auto tabs = f.tabs();
  const auto memory = f.stack.memory();
  const engine e(tabs, memory);
  exception_header ex{};
  // The search phase passes over the rule; the cleanup phase steps through frame 1 and
  // refuses to install frame 2, whose register would not be restored.
  CHECK(e.raise(&ex, f.start).code == reason::fatal_phase2_error);
  REQUIRE(calls.size() == 6U);
  CHECK_EQ(calls[2].actions, action::search_phase);
  CHECK_EQ(calls[5].frame, 2U);
  CHECK_EQ(calls[5].actions, action::cleanup_phase | action::handler_frame);
}

TEST_CASE("raise: an untracked register saved by the installed frame itself is no hazard") {
  script s;
  s.search[2] = reason::handler_found;
  s.cleanup[2] = reason::install_context;
  reset(s);
  const four_frames f(2);
  const auto tabs = f.tabs();
  const auto memory = f.stack.memory();
  const engine e(tabs, memory);
  exception_header ex{};
  const outcome out = e.raise(&ex, f.start);
  REQUIRE(out.code == reason::install_context);
  CHECK_EQ(out.install.pc, functions[2] + landing);
  // A backtrace passes over it too.
  int frames = 0;
  const auto count = [](context*, void* argument) {
    ++*static_cast<int*>(argument);
    return reason::no_reason;
  };
  const four_frames g(0);
  const auto g_tabs = g.tabs();
  const auto g_memory = g.stack.memory();
  CHECK(engine(g_tabs, g_memory).backtrace(count, &frames, g.start) == reason::end_of_stack);
  CHECK_EQ(frames, 5);
}

TEST_CASE("raise: no handler is the end of the stack, and nothing is cleaned up") {
  reset({});
  const four_frames f;
  const auto tabs = f.tabs();
  const auto memory = f.stack.memory();
  const engine e(tabs, memory);
  exception_header ex{};
  CHECK(e.raise(&ex, f.start).code == reason::end_of_stack);
  CHECK_EQ(calls.size(), 3U);
  for (const auto& c : calls) {
    CHECK_EQ(c.actions, action::search_phase);
  }
}

TEST_CASE("raise: a personality's failure in either phase is fatal") {
  script s;
  s.search[1] = reason::fatal_phase1_error;
  reset(s);
  const four_frames f;
  const auto tabs = f.tabs();
  const auto memory = f.stack.memory();
  const engine e(tabs, memory);
  exception_header ex{};
  CHECK(e.raise(&ex, f.start).code == reason::fatal_phase1_error);

  script handler_continues;
  handler_continues.search[2] = reason::handler_found;
  reset(handler_continues);
  CHECK(e.raise(&ex, f.start).code == reason::fatal_phase2_error);

  script cleanup_fails;
  cleanup_fails.search[2] = reason::handler_found;
  cleanup_fails.cleanup[0] = reason::normal_stop;
  reset(cleanup_fails);
  CHECK(e.raise(&ex, f.start).code == reason::fatal_phase2_error);

  // The cleanup phase ends at the handler frame: frame 2 above it is never asked.
  script above;
  above.cleanup[2] = reason::install_context;
  reset(above);
  ex.private_2 = four_frames::sp(1) + 2 * w; // frame 1's CFA
  CHECK(e.cleanup(&ex, f.start).code == reason::fatal_phase2_error);
  CHECK_EQ(calls.size(), 2U);

  // The cleanup phase alone, toward a handler frame that is not on the stack.
  reset({});
  ex.private_2 = 1;
  CHECK(e.cleanup(&ex, f.start).code == reason::fatal_phase2_error);
  CHECK_EQ(calls.size(), 3U);
}

TEST_CASE("raise: a table failure in the search phase is fatal") {
  reset({});
  four_frames f;
  f.start.value[native_arch::stack_pointer] = 0x100; // outside the stack image
  const auto tabs = f.tabs();
  const auto memory = f.stack.memory();
  const engine e(tabs, memory);
  exception_header ex{};
  CHECK(e.raise(&ex, f.start).code == reason::fatal_phase1_error);
}

namespace {

struct stop_log {
  std::vector<int> actions{};
  std::size_t stop_at = 99;
};

reason stop(int /*version*/, int actions, std::uint64_t /*exception_class*/,
            exception_header* /*exception*/, context* /*frame*/, void* argument) {
  auto* log = static_cast<stop_log*>(argument);
  log->actions.push_back(actions);
  return log->actions.size() > log->stop_at ? reason::fatal_phase2_error : reason::no_reason;
}

} // namespace

TEST_CASE("forced unwind: the stop function sees every frame and the end of the stack") {
  reset({});
  const four_frames f;
  const auto tabs = f.tabs();
  const auto memory = f.stack.memory();
  const engine e(tabs, memory);
  stop_log log;
  exception_header ex{.private_1 = reinterpret_cast<std::uintptr_t>(&stop),
                      .private_2 = reinterpret_cast<std::uintptr_t>(&log)};
  CHECK(e.forced(&ex, f.start).code == reason::end_of_stack);
  REQUIRE(log.actions.size() == 5U);
  CHECK_EQ(log.actions[0], action::force_unwind | action::cleanup_phase);
  CHECK_EQ(log.actions[4], action::force_unwind | action::cleanup_phase | action::end_of_stack);
  REQUIRE(calls.size() == 3U);
  CHECK_EQ(calls[0].actions, action::force_unwind | action::cleanup_phase);

  stop_log refusing{.stop_at = 1};
  ex.private_2 = reinterpret_cast<std::uintptr_t>(&refusing);
  CHECK(e.forced(&ex, f.start).code == reason::fatal_phase2_error);
}

TEST_CASE("forced unwind: a cleanup installs, and resume continues the forced walk") {
  script s;
  s.cleanup[1] = reason::install_context;
  reset(s);
  const four_frames f;
  const auto tabs = f.tabs();
  const auto memory = f.stack.memory();
  const engine e(tabs, memory);
  stop_log log;
  exception_header ex{.private_1 = reinterpret_cast<std::uintptr_t>(&stop),
                      .private_2 = reinterpret_cast<std::uintptr_t>(&log)};
  const outcome out = e.forced(&ex, f.start);
  REQUIRE(out.code == reason::install_context);
  CHECK_EQ(out.install.pc, functions[1] + landing);

  reset({});
  registers<native_arch> pad = f.start;
  pad.pc = functions[2] + 0x10;
  pad.value[native_arch::stack_pointer] = four_frames::sp(2);
  log.actions.clear();
  CHECK(e.resume(&ex, pad).code == reason::end_of_stack);
  CHECK_EQ(log.actions.size(), 3U);
  CHECK(e.resume_or_rethrow(&ex, pad).code == reason::end_of_stack);
}

TEST_CASE("forced unwind: installing past a frame that saved an untracked register is fatal") {
  script s;
  s.cleanup[2] = reason::install_context;
  reset(s);
  const four_frames f(0);
  const auto tabs = f.tabs();
  const auto memory = f.stack.memory();
  const engine e(tabs, memory);
  stop_log log;
  exception_header ex{.private_1 = reinterpret_cast<std::uintptr_t>(&stop),
                      .private_2 = reinterpret_cast<std::uintptr_t>(&log)};
  CHECK(e.forced(&ex, f.start).code == reason::fatal_phase2_error);
  CHECK_EQ(calls.size(), 3U);
}

TEST_CASE("resume_or_rethrow: a raise is raised again from the given frame") {
  script s;
  s.search[3] = reason::handler_found; // frame 3 has no personality: never asked
  s.search[2] = reason::handler_found;
  s.cleanup[2] = reason::install_context;
  reset(s);
  const four_frames f;
  const auto tabs = f.tabs();
  const auto memory = f.stack.memory();
  const engine e(tabs, memory);
  exception_header ex{.private_2 = 5};
  registers<native_arch> from = f.start;
  from.pc = functions[1] + 0x20;
  from.value[native_arch::stack_pointer] = four_frames::sp(1);
  const outcome out = e.resume_or_rethrow(&ex, from);
  REQUIRE(out.code == reason::install_context);
  CHECK_EQ(calls[0].frame, 1U);
  CHECK_EQ(calls[0].actions, action::search_phase);
  CHECK_EQ(ex.private_2, four_frames::sp(2) + 2 * w);
}

namespace {

reason trace(context* frame, void* argument) {
  auto* seen = static_cast<std::vector<word>*>(argument);
  seen->push_back(frame->regs.pc);
  return seen->size() > 10 ? reason::normal_stop : reason::no_reason;
}

reason refuse(context* /*frame*/, void* /*argument*/) { return reason::normal_stop; }

} // namespace

TEST_CASE("backtrace: every frame, the end of the stack included, and a trace that stops") {
  reset({});
  const four_frames f;
  const auto tabs = f.tabs();
  const auto memory = f.stack.memory();
  const engine e(tabs, memory);
  std::vector<word> seen;
  CHECK(e.backtrace(&trace, &seen, f.start) == reason::end_of_stack);
  REQUIRE(seen.size() == 5U);
  CHECK_EQ(seen[0], functions[0] + 4);
  CHECK_EQ(seen[1], functions[1] + 0x10);
  CHECK_EQ(seen[3], functions[3] + 0x10);
  CHECK_EQ(seen[4], 0U);
  CHECK(e.backtrace(&refuse, nullptr, f.start) == reason::fatal_phase1_error);
  CHECK(calls.empty());
}

TEST_CASE("engine: the caller of a frame, and the enclosing function") {
  const four_frames f;
  const auto tabs = f.tabs();
  const auto memory = f.stack.memory();
  const engine e(tabs, memory);
  const auto caller = e.caller_of(f.start);
  REQUIRE(caller.has_value());
  CHECK_EQ(caller->pc, functions[1] + 0x10);
  CHECK_EQ(caller->value[native_arch::stack_pointer], four_frames::sp(1));
  registers<native_arch> nowhere = f.start;
  nowhere.pc = 0x900000;
  CHECK(e.caller_of(nowhere).error_or(no_error) == error::no_entry);
  CHECK_EQ(e.enclosing_function(functions[2] + 0x33), functions[2]);
  CHECK_EQ(e.enclosing_function(0x900000), 0U);
}
