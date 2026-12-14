// __gxx_personality_v0 (abi.hpp): the decision of personality.hpp over the image's LSDAs,
// with catch clauses matched through `std::type_info::__do_catch` (src/type_info.cpp), and
// the ABI's protocol around it (Itanium C++ ABI, 1.6.3 and 1.6.4): the search phase
// caches its findings in a native exception's record, which the cleanup phase installs in
// the handler frame without reading the table again.
//
// One protocol core (`frame_action`) serves both ABIs. The Itanium entry passes its
// actions through. The Arm EHABI entry (IHI 0038, 7.3) maps the request to actions
// (`ehabi_actions`), keeps the handler frame's stack pointer in the control block's
// `barrier_cache.sp` (its native records cache the rest, as on the other targets),
// unwinds the frame itself when the core lets the unwind go on, and puts the exception
// on the core's cleanup stack before installing a cleanup, which `__cxa_end_cleanup`
// resumes.
#include <cstdint>
#include <typeinfo>

#include <vtr/cxxabi/abi.hpp>
#include <vtr/cxxabi/personality.hpp>

namespace {

using vtr::cxxabi::found;
using vtr::cxxabi::record;
using vtr::unwind::context;
using vtr::unwind::exception_header;
using vtr::unwind::reason;
using word = vtr::unwind::native_arch::word;
namespace action = vtr::unwind::action;

// Matches catch clauses against the thrown type: the clause's type-info decides
// (`__do_catch`), and the object as the handler sees it is kept. For a thrown pointer
// that is the pointer's value, which a pointer handler receives from
// `__cxa_begin_catch` (Itanium C++ ABI 2.5.3) and a base-class conversion adjusts.
class type_matcher {
public:
  type_matcher(const std::type_info* thrown, void* object) noexcept
      : thrown_(thrown), object_(pointer_value(thrown, object)), adjusted_(object_) {}

  [[nodiscard]] bool native() const noexcept { return thrown_ != nullptr; }
  bool catches(word type) noexcept {
    const auto* clause = reinterpret_cast<const std::type_info*>(type); // NOLINT: the table's
    void* object = object_;
    if (!clause->__do_catch(thrown_, &object, 1)) {
      return false;
    }
    adjusted_ = object;
    return true;
  }
  [[nodiscard]] void* adjusted() const noexcept { return adjusted_; }

private:
  static void* pointer_value(const std::type_info* thrown, void* object) noexcept {
    return thrown != nullptr && thrown->__is_pointer_p() ? *static_cast<void**>(object) : object;
  }

  const std::type_info* thrown_;
  void* object_;
  void* adjusted_;
};

// What the core decided, and for an installed landing pad whether it is a cleanup.
struct verdict_of_frame {
  reason code = reason::continue_unwind;
  bool cleanup = false;
};

verdict_of_frame install(context* frame, exception_header* header, std::int64_t switch_value,
                         word landing_pad) noexcept {
  using vtr::unwind::native_arch;
  _Unwind_SetGR(frame, static_cast<int>(native_arch::exception_data[0]),
                reinterpret_cast<std::uintptr_t>(header));
  _Unwind_SetGR(frame, static_cast<int>(native_arch::exception_data[1]),
                static_cast<_Unwind_Word>(switch_value));
  _Unwind_SetIP(frame, landing_pad);
  return {.code = reason::install_context, .cleanup = switch_value == 0};
}

// The frame's action for `actions` (the Itanium ABI's bits). Errors are the phase's
// fatal code.
verdict_of_frame frame_action(int actions, exception_header* header, context* frame) noexcept {
  const bool search = (actions & action::search_phase) != 0;
  const reason fatal = search ? reason::fatal_phase1_error : reason::fatal_phase2_error;
  record* native = vtr::cxxabi::is_native(header) ? vtr::cxxabi::record_of(header) : nullptr;
  if (native != nullptr && actions == (action::cleanup_phase | action::handler_frame)) {
    return install(frame, header, native->switch_value, native->landing_pad);
  }
  const word lsda = _Unwind_GetLanguageSpecificData(frame);
  if (lsda == 0) {
    return {};
  }
  int exact = 0;
  word ip = _Unwind_GetIPInfo(frame, &exact);
  if (exact == 0) {
    --ip; // a return address: the call is the instruction before it
  }
  record* primary = native != nullptr ? vtr::cxxabi::primary_of(native) : nullptr;
  type_matcher matcher(primary != nullptr ? static_cast<const std::type_info*>(primary->type)
                                          : nullptr,
                       primary != nullptr ? vtr::cxxabi::object_of(primary) : nullptr);
  const vtr::unwind::direct_memory<word> memory;
  const auto verdict = vtr::cxxabi::decide(vtr::cxxabi::except_table(), lsda,
                                           static_cast<word>(_Unwind_GetRegionStart(frame)), ip,
                                           (actions & action::force_unwind) == 0, matcher, memory);
  if (!verdict) {
    return {.code = fatal};
  }
  const found what = verdict->what;
  if (what == found::terminate) {
    __cxxabiv1::__cxa_call_terminate(header);
  }
  if (search) {
    if (what != found::handler) {
      return {};
    }
    if (native != nullptr) {
      native->switch_value = static_cast<int>(verdict->switch_value);
      native->landing_pad = verdict->landing_pad;
      native->adjusted = matcher.adjusted();
    }
    return {.code = reason::handler_found};
  }
  const bool forced = (actions & action::force_unwind) != 0;
  if (what == found::handler && (forced || (actions & action::handler_frame) != 0)) {
    // A forced unwind's catch (...), or a foreign exception's handler (a native one's was
    // cached in the search phase).
    return install(frame, header, verdict->switch_value, verdict->landing_pad);
  }
  if ((actions & action::handler_frame) != 0) {
    return {.code = reason::fatal_phase2_error}; // the handler the search found is gone
  }
  if (what == found::cleanup) {
    return install(frame, header, 0, verdict->landing_pad);
  }
  // A handler the search phase passed over (a broken table): the unwind cannot go on.
  return {.code = what == found::handler ? reason::fatal_phase2_error : reason::continue_unwind};
}

} // namespace

#if defined(VTR_UNWIND_EHABI)
extern "C" reason __gxx_personality_v0(int state, exception_header* header,
                                       context* frame) noexcept {
  if (header == nullptr || frame == nullptr) {
    return reason::failure;
  }
  const auto sp = static_cast<std::uintptr_t>(_Unwind_GetCFA(frame));
  const auto request = vtr::cxxabi::ehabi_actions(state, header->barrier_cache.sp, sp);
  using kind = vtr::cxxabi::ehabi_request::kind;
  if (request.what == kind::invalid) {
    return reason::failure;
  }
  if (request.what == kind::decide) {
    const verdict_of_frame verdict = frame_action(request.actions, header, frame);
    if (verdict.code == reason::handler_found) {
      header->barrier_cache.sp = sp;
      return verdict.code;
    }
    if (verdict.code == reason::install_context) {
      return !verdict.cleanup || vtr::cxxabi::begin_cleanup(header) ? verdict.code
                                                                    : reason::failure;
    }
    if (verdict.code != reason::continue_unwind) {
      return reason::failure;
    }
  }
  return vtr::unwind::unwind_frame(frame);
}
#else
extern "C" reason __gxx_personality_v0(int version, int actions, std::uint64_t /*exception_class*/,
                                       exception_header* header, context* frame) noexcept {
  if (version != 1 || header == nullptr || frame == nullptr) {
    return (actions & action::search_phase) != 0 ? reason::fatal_phase1_error
                                                 : reason::fatal_phase2_error;
  }
  return frame_action(actions, header, frame).code;
}
#endif
