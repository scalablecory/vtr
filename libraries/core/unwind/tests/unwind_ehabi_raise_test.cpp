// The Arm EHABI engine (ehabi_raise.hpp; IHI 0038, section 7): a raise's two phases, the
// resume after a cleanup, the forced unwind and the backtrace over a hand-written index
// and stack of four frames, with a scripted personality routine that records each call,
// unwinds its frame by the entry's instructions, and answers as the case scripts it.
#include <array>
#include <cstdint>
#include <vector>

#include <vtr/testing/testing.hpp>
#include <vtr/unwind/ehabi_raise.hpp>
#include <vtr/unwind/testing/builder.hpp>
#include <vtr/unwind/testing/ehabi_builder.hpp>

using vtr::unwind::arm;
using vtr::unwind::error;
using vtr::unwind::max_frames;
using vtr::unwind::reason;
using vtr::unwind::registers;
using namespace vtr::unwind::ehabi;
using vtr::unwind::testing::no_error;
using vtr::unwind::testing::stack_image;
namespace build = vtr::unwind::testing::ehabi_tables;

namespace {

constexpr std::array<word, 4> functions{0x1000, 0x2000, 0x3000, 0x4000};
constexpr word stack_base = 0x20000000;
constexpr word frame_bytes = 16; // two words skipped, then r4 and lr
constexpr word landing = 0x81;   // a landing pad's offset (Thumb)
constexpr word none = 4;         // no frame

// What the routine answers in one frame, by request.
enum class answer : std::uint8_t { unwind, handler, install, stay, fail };

struct script {
  std::array<answer, 4> search{answer::unwind, answer::unwind, answer::unwind, answer::unwind};
  std::array<answer, 4> cleanup{answer::unwind, answer::unwind, answer::unwind, answer::unwind};
};

struct call {
  word frame;
  int st;
};

// Four frames, 0 (innermost) to 3; frame i stands at sp = base + 16 * i and returns
// into frame i + 1, frame 3 to pc 0 (the end of the stack). `untracked_in` saves a
// floating-point register in that frame; `cant_unwind_in` gives that function
// EXIDX_CANTUNWIND; `exception_return_from` returns from that frame with EXC_RETURN.
struct four_frames {
  build::image index{0x8000, 0x9000};
  stack_image<word> stack{stack_base, 16};
  tables tabs{};
  registers<arm> start{};
  script answers{};
  std::vector<call> calls;

  explicit four_frames(word untracked_in = none, word cant_unwind_in = none,
                       word exception_return_from = none) {
    for (word i = 0; i < 4; ++i) {
      if (i == cant_unwind_in) {
        index.add(build::cant_unwind(functions[i]));
      } else if (i == untracked_in) {
        index.add(build::inline_pr0(functions[i], {0xc9, 0x00, 0xa8})); // vpop d0; pop r4, lr
      } else {
        index.add(build::inline_pr0(functions[i], {0x01, 0xa8})); // vsp += 8; pop r4, lr
      }
      stack.store(sp(i) + 8, 0x40 + i);
      const word lr = i == 3 ? 0 : functions[i + 1] + 0x11;
      stack.store(sp(i) + 12, i == exception_return_from ? 0xfffffffdU : lr);
    }
    tabs = index.tables();
    start.pc = functions[0] + 0x21;
    start.value[arm::stack_pointer] = sp(0);
  }
  static constexpr word sp(word i) { return stack_base + frame_bytes * i; }

  [[nodiscard]] word frame_of(const context& frame) const {
    for (word i = 0; i < 4; ++i) {
      if (frame.frame.fnstart == functions[i]) {
        return i;
      }
    }
    return none;
  }
};

// The scripted routine: records, then answers for its frame and the request.
struct scripted {
  four_frames* frames;
  reason operator()(int st, control_block* exception, context* frame) const {
    const word i = frames->frame_of(*frame);
    frames->calls.push_back({i, st});
    if (i == none || exception->pr_cache.fnstart != functions[i]) {
      return reason::failure;
    }
    const bool search =
        (st & state::action_mask) == state::virtual_unwind_frame && (st & state::force_unwind) == 0;
    const bool only_unwind = (st & state::action_mask) == state::virtual_unwind_frame;
    const answer a = only_unwind && !search ? answer::unwind
                     : search               ? frames->answers.search.at(i)
                                            : frames->answers.cleanup.at(i);
    switch (a) {
    case answer::unwind:
      return unwind_frame(frames->tabs, *frame, frames->stack.memory());
    case answer::handler:
      exception->barrier_cache.sp = frame->regs.value[arm::stack_pointer];
      return reason::handler_found;
    case answer::install:
      frame->regs.pc = functions.at(i) + landing;
      frame->regs.value[0] = reinterpret_cast<std::uintptr_t>(exception) & 0xffffffffU; // NOLINT
      return reason::install_context;
    case answer::stay:
      return reason::continue_unwind;
    case answer::fail:
      return reason::failure;
    }
    return reason::failure;
  }
};

constexpr int starting = state::unwind_frame_starting;
constexpr int resuming = state::unwind_frame_resume;
constexpr int only_unwind = state::virtual_unwind_frame | state::force_unwind;

std::vector<call> expect(std::initializer_list<call> list) { return list; }
bool operator==(const call& a, const call& b) { return a.frame == b.frame && a.st == b.st; }

} // namespace

TEST_CASE("ehabi raise: the search phase finds the handler, the cleanup phase installs a cleanup") {
  four_frames f;
  f.answers.search[2] = answer::handler;
  f.answers.cleanup[1] = answer::install;
  const scripted routines{&f};
  const engine e(f.tabs, routines);
  control_block ucb{};
  const auto out = e.raise(ucb, f.start);
  CHECK(out.code == reason::install_context);
  CHECK_EQ(out.install.pc, functions[1] + landing);
  CHECK_EQ(out.install.value[arm::stack_pointer], four_frames::sp(1));
  CHECK_EQ(out.install.value[4], word{0x40}); // frame 0 restored its caller's r4
  CHECK_EQ(ucb.barrier_cache.sp, std::uintptr_t{four_frames::sp(2)});
  CHECK_EQ(ucb.unwinder_cache.reserved[2], std::uintptr_t{four_frames::sp(1)});
  CHECK(f.calls == expect({{0, 0}, {1, 0}, {2, 0}, {0, starting}, {1, starting}}));
}

TEST_CASE("ehabi raise: resume asks the cleanup's frame to resume, then goes on to the handler") {
  four_frames f;
  f.answers.search[2] = answer::handler;
  f.answers.cleanup[1] = answer::install;
  f.answers.cleanup[2] = answer::install;
  const scripted routines{&f};
  const engine e(f.tabs, routines);
  control_block ucb{};
  const auto pad = e.raise(ucb, f.start);
  f.answers.cleanup[1] = answer::unwind;
  f.calls.clear();
  const auto out = e.resume(ucb, pad.install);
  CHECK(out.code == reason::install_context);
  CHECK_EQ(out.install.pc, functions[2] + landing);
  CHECK(f.calls == expect({{1, resuming}, {2, starting}}));
  CHECK_EQ(ucb.unwinder_cache.reserved[2], std::uintptr_t{four_frames::sp(2)});
}

TEST_CASE("ehabi raise: resume from a frame below the cleanup's only unwinds that frame") {
  four_frames f; // frame 0 plays __cxa_end_cleanup, called from frame 1's cleanup
  f.answers.cleanup[2] = answer::install;
  const scripted routines{&f};
  const engine e(f.tabs, routines);
  control_block ucb{};
  ucb.barrier_cache.sp = four_frames::sp(2);
  ucb.unwinder_cache.reserved[2] = four_frames::sp(1);
  const auto out = e.resume(ucb, f.start);
  CHECK(out.code == reason::install_context);
  CHECK(f.calls == expect({{0, only_unwind}, {1, resuming}, {2, starting}}));
}

TEST_CASE("ehabi raise: resume with no cleanup installed, or walking past its frame, fails") {
  four_frames f;
  const scripted routines{&f};
  const engine e(f.tabs, routines);
  control_block ucb{};
  CHECK(e.resume(ucb, f.start).code == reason::failure);
  CHECK(f.calls.empty());
  ucb.unwinder_cache.reserved[2] = four_frames::sp(1) + 4; // no frame stands there
  CHECK(e.resume(ucb, f.start).code == reason::failure);
  CHECK(f.calls == expect({{0, only_unwind}, {1, only_unwind}}));
}

TEST_CASE("ehabi raise: no handler is the end of the stack, and nothing is cleaned up") {
  four_frames f;
  const scripted routines{&f};
  const engine e(f.tabs, routines);
  control_block ucb{};
  CHECK(e.raise(ucb, f.start).code == reason::end_of_stack);
  CHECK(f.calls == expect({{0, 0}, {1, 0}, {2, 0}, {3, 0}}));
}

TEST_CASE("ehabi raise: an EXIDX_CANTUNWIND function ends the walk") {
  four_frames f(none, 2);
  const scripted routines{&f};
  const engine e(f.tabs, routines);
  control_block ucb{};
  CHECK(e.raise(ucb, f.start).code == reason::end_of_stack);
  CHECK(f.calls == expect({{0, 0}, {1, 0}}));
}

TEST_CASE("ehabi raise: an exception return value in lr ends the walk at the exception frame") {
  four_frames f(none, none, 1);
  const scripted routines{&f};
  const engine e(f.tabs, routines);
  control_block ucb{};
  CHECK(e.search(ucb, f.start) == reason::end_of_stack);
  CHECK(f.calls == expect({{0, 0}, {1, 0}}));
  registers<arm> fnc_return = f.start;
  fnc_return.pc = 0xfefffffeU;
  f.calls.clear();
  CHECK(e.search(ucb, fnc_return) == reason::end_of_stack);
  CHECK(f.calls.empty());
}

TEST_CASE("ehabi raise: a routine that fails, or leaves its frame unmoved, fails the walk") {
  for (const answer a : {answer::stay, answer::fail}) {
    four_frames f;
    f.answers.search[1] = a;
    const scripted routines{&f};
    const engine e(f.tabs, routines);
    control_block ucb{};
    CHECK(e.raise(ucb, f.start).code == reason::failure);
    CHECK(f.calls == expect({{0, 0}, {1, 0}}));
  }
}

TEST_CASE("ehabi raise: a cleanup-phase frame that passes the handler's frame fails") {
  four_frames f;
  f.answers.search[2] = answer::handler;
  const scripted routines{&f};
  const engine e(f.tabs, routines);
  control_block ucb{};
  CHECK(e.raise(ucb, f.start).code == reason::failure);
  CHECK(f.calls == expect({{0, 0}, {1, 0}, {2, 0}, {0, starting}, {1, starting}, {2, starting}}));
}

TEST_CASE("ehabi raise: installing past a frame that skipped floating-point registers fails") {
  four_frames f(0);
  f.answers.search[2] = answer::handler;
  f.answers.cleanup[2] = answer::install;
  const scripted routines{&f};
  const engine e(f.tabs, routines);
  control_block ucb{};
  CHECK(e.raise(ucb, f.start).code == reason::failure);
}

TEST_CASE("ehabi raise: a floating-point save in the installed frame itself is no hazard") {
  four_frames f(2);
  f.answers.search[2] = answer::handler;
  f.answers.cleanup[2] = answer::install;
  const scripted routines{&f};
  const engine e(f.tabs, routines);
  control_block ucb{};
  CHECK(e.raise(ucb, f.start).code == reason::install_context);
}

namespace {

struct stop_record {
  std::vector<int> states;
  std::vector<word> pcs;
  reason answer = reason::no_reason;
  std::uint64_t exception_class = 0;
};

reason stop(int version, int states, std::uint64_t exception_class, control_block* /*ucb*/,
            context* frame, void* argument) noexcept {
  auto* record = static_cast<stop_record*>(argument);
  record->states.push_back(version == 1 ? states : -1);
  record->pcs.push_back(frame->regs.pc);
  record->exception_class = exception_class;
  return record->answer;
}

} // namespace

TEST_CASE("ehabi forced: the stop function sees every frame, the last at the end of the stack") {
  four_frames f;
  const scripted routines{&f};
  const engine e(f.tabs, routines);
  control_block ucb{};
  ucb.exception_class = 0x1234;
  stop_record record;
  CHECK(e.forced(ucb, &stop, &record, f.start).code == reason::end_of_stack);
  constexpr int forced = starting | state::force_unwind;
  const std::vector<int> states{forced, forced, forced, forced, forced | state::end_of_stack};
  CHECK(record.states == states);
  CHECK_EQ(record.pcs.back(), word{0});
  CHECK_EQ(record.exception_class, std::uint64_t{0x1234});
  CHECK(f.calls == expect({{0, forced}, {1, forced}, {2, forced}, {3, forced}}));
}

TEST_CASE("ehabi forced: a stop function that answers stops the walk with a failure") {
  four_frames f;
  const scripted routines{&f};
  const engine e(f.tabs, routines);
  control_block ucb{};
  stop_record record;
  record.answer = reason::fatal_phase2_error;
  CHECK(e.forced(ucb, &stop, &record, f.start).code == reason::failure);
  CHECK_EQ(record.states.size(), std::size_t{1});
  CHECK(f.calls.empty());
}

TEST_CASE("ehabi forced: a cleanup's resume goes on with the forced walk") {
  four_frames f;
  f.answers.cleanup[1] = answer::install;
  const scripted routines{&f};
  const engine e(f.tabs, routines);
  control_block ucb{};
  stop_record record;
  const auto pad = e.forced(ucb, &stop, &record, f.start);
  CHECK(pad.code == reason::install_context);
  f.answers.cleanup[1] = answer::unwind;
  f.calls.clear();
  record.states.clear();
  CHECK(e.resume(ucb, pad.install).code == reason::end_of_stack);
  constexpr int forced = starting | state::force_unwind;
  CHECK_EQ(record.states.front(), resuming | state::force_unwind);
  CHECK(f.calls == expect({{1, resuming | state::force_unwind}, {2, forced}, {3, forced}}));
}

TEST_CASE("ehabi forced: resume_or_rethrow raises again, or forces again after a forced unwind") {
  four_frames f;
  const scripted routines{&f};
  const engine e(f.tabs, routines);
  control_block ucb{};
  CHECK(e.resume_or_rethrow(ucb, f.start).code == reason::end_of_stack);
  CHECK(f.calls == expect({{0, 0}, {1, 0}, {2, 0}, {3, 0}}));
  stop_record record;
  ucb.unwinder_cache.reserved[0] = reinterpret_cast<std::uintptr_t>(&stop);   // NOLINT
  ucb.unwinder_cache.reserved[1] = reinterpret_cast<std::uintptr_t>(&record); // NOLINT
  f.calls.clear();
  CHECK(e.resume_or_rethrow(ucb, f.start).code == reason::end_of_stack);
  CHECK_EQ(record.states.size(), std::size_t{5});
}

namespace {

struct trace_record {
  std::vector<word> pcs;
  std::vector<bool> located;
  std::size_t stop_after = ~std::size_t{0};
};

reason trace(context* frame, void* argument) noexcept {
  auto* record = static_cast<trace_record*>(argument);
  record->pcs.push_back(frame->regs.pc);
  record->located.push_back(frame->located);
  return record->pcs.size() >= record->stop_after ? reason::end_of_stack : reason::no_reason;
}

} // namespace

TEST_CASE("ehabi backtrace: every frame is traced, the end of the stack included") {
  four_frames f;
  const scripted routines{&f};
  const engine e(f.tabs, routines);
  trace_record record;
  CHECK(e.backtrace(&trace, &record, f.start) == reason::end_of_stack);
  const std::vector<word> pcs{functions[0] + 0x21, functions[1] + 0x11, functions[2] + 0x11,
                              functions[3] + 0x11, 0};
  CHECK(record.pcs == pcs);
  CHECK(!record.located.back());
  CHECK(f.calls ==
        expect({{0, only_unwind}, {1, only_unwind}, {2, only_unwind}, {3, only_unwind}}));
}

TEST_CASE("ehabi backtrace: a trace function that answers stops the walk with a failure") {
  four_frames f;
  const scripted routines{&f};
  const engine e(f.tabs, routines);
  trace_record record;
  record.stop_after = 2;
  CHECK(e.backtrace(&trace, &record, f.start) == reason::failure);
  CHECK_EQ(record.pcs.size(), std::size_t{2});
}

TEST_CASE("ehabi backtrace: a stack deeper than max_frames fails at the bound") {
  // One function whose every frame returns into itself, 16 bytes up.
  build::image index(0x8000, 0x9000);
  index.add(build::inline_pr0(0x1000, {0x01, 0xa8}));
  const auto t = index.tables();
  constexpr word frames = max_frames + 4;
  stack_image<word> stack(stack_base, 4 * frames);
  for (word i = 0; i < frames; ++i) {
    stack.store(stack_base + 16 * i + 12, 0x1011);
  }
  const auto memory = stack.memory();
  const auto routines = [&](int st, control_block*, context* frame) {
    return compact_personality(st, t, *frame, memory);
  };
  const engine e(t, routines);
  registers<arm> start;
  start.pc = 0x1011;
  start.value[arm::stack_pointer] = stack_base;
  trace_record record;
  CHECK(e.backtrace(&trace, &record, start) == reason::failure);
  CHECK_EQ(record.pcs.size(), max_frames + 1);
  control_block ucb{};
  CHECK(e.search(ucb, start) == reason::failure);
}

TEST_CASE("ehabi backtrace: a frame its routine leaves unmoved fails the walk at once") {
  build::image index(0x8000, 0x9000);
  index.add(build::inline_pr0(0x1000, {0xb0})); // finish: pc = lr, sp unchanged
  const auto t = index.tables();
  stack_image<word> stack(stack_base, 4);
  const auto memory = stack.memory();
  const auto routines = [&](int st, control_block*, context* frame) {
    return compact_personality(st, t, *frame, memory);
  };
  const engine e(t, routines);
  registers<arm> start;
  start.pc = 0x1011;
  start.value[arm::return_address] = 0x1011;
  start.value[arm::stack_pointer] = stack_base;
  trace_record record;
  CHECK(e.backtrace(&trace, &record, start) == reason::failure);
  CHECK_EQ(record.pcs.size(), std::size_t{1});
  CHECK_EQ(e.caller_of(start).error_or(no_error), error::malformed);
}

TEST_CASE("ehabi engine: a return address at the next function's start is its caller's") {
  // A noreturn call as a function's last instruction returns to the next one's first:
  // the lookup is at the return address minus one.
  four_frames f;
  f.stack.store(four_frames::sp(0) + 12, functions[2] + 1); // frame 0 returns to fn 2's start
  const scripted routines{&f};
  const engine e(f.tabs, routines);
  control_block ucb{};
  CHECK(e.search(ucb, f.start) == reason::end_of_stack);
  CHECK(f.calls == expect({{0, 0}, {1, 0}, {2, 0}, {3, 0}}));
}

TEST_CASE("ehabi engine: caller_of gives the caller's registers, or no entry at the end") {
  four_frames f;
  const scripted routines{&f};
  const engine e(f.tabs, routines);
  const auto caller = e.caller_of(f.start);
  CHECK(caller.has_value());
  CHECK_EQ(caller->pc, functions[1] + 0x11);
  CHECK_EQ(caller->value[arm::stack_pointer], four_frames::sp(1));
  CHECK_EQ(caller->value[4], word{0x40});
  registers<arm> end = f.start;
  end.pc = 0;
  CHECK_EQ(e.caller_of(end).error_or(no_error), error::no_entry);
  CHECK_EQ(e.enclosing_function(functions[2] + 0x30), functions[2]);
  CHECK_EQ(e.enclosing_function(0x10), word{0});
}

TEST_CASE("ehabi compact routines: descriptors fail every request but a backtrace's") {
  build::image index(0x8000, 0x9000);
  index.add(build::compact(0x1000, 1, {0x01, 0xa8}, {0x00000010, 0x1, 0x0}))
      .add(build::compact(0x2000, 2, {0x01, 0xa8}, {0}))
      .add(build::generic(0x3000, 0x6001, {0x01, 0xa8}, {0}))
      .add(build::inline_pr0(0x4000, {0x80, 0x00})); // refuse to unwind
  const auto t = index.tables();
  stack_image<word> stack(stack_base, 4);
  stack.store(stack_base + 12, 0x1011);
  const auto memory = stack.memory();
  const auto at = [&](word pc, int st) {
    context frame;
    frame.frame = **find_entry(t, pc);
    frame.regs.value[arm::stack_pointer] = stack_base;
    return compact_personality(st, t, frame, memory);
  };
  CHECK(at(0x1000, starting) == reason::failure);
  CHECK(at(0x1000, 0) == reason::failure);
  CHECK(at(0x1000, only_unwind) == reason::continue_unwind);
  CHECK(at(0x2000, starting) == reason::continue_unwind); // an empty descriptor list
  CHECK(at(0x2000, 0) == reason::continue_unwind);
  CHECK(at(0x3000, only_unwind) == reason::failure); // not a compact entry
  CHECK(at(0x4000, only_unwind) == reason::failure); // its instructions refuse
}
