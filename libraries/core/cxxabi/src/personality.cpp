// __gxx_personality_v0 (abi.hpp): the decision of personality.hpp over the image's
// .gcc_except_table, with catch clauses matched through `std::type_info::__do_catch`
// (src/type_info.cpp), and the ABI's protocol around it (Itanium C++ ABI, 1.6.3 and
// 1.6.4): the search phase caches its findings in a native exception's record, which the
// cleanup phase installs in the handler frame without reading the table again.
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
// (`__do_catch`), and the object as the handler sees it is kept.
class type_matcher {
public:
  type_matcher(const std::type_info* thrown, void* object) noexcept
      : thrown_(thrown), object_(object), adjusted_(object) {}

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
  const std::type_info* thrown_;
  void* object_;
  void* adjusted_;
};

reason install(context* frame, exception_header* header, std::int64_t switch_value,
               word landing_pad) noexcept {
  using vtr::unwind::native_arch;
  _Unwind_SetGR(frame, static_cast<int>(native_arch::exception_data[0]),
                reinterpret_cast<std::uintptr_t>(header));
  _Unwind_SetGR(frame, static_cast<int>(native_arch::exception_data[1]),
                static_cast<_Unwind_Word>(switch_value));
  _Unwind_SetIP(frame, landing_pad);
  return reason::install_context;
}

} // namespace

extern "C" reason __gxx_personality_v0(int version, int actions, std::uint64_t /*exception_class*/,
                                       exception_header* header, context* frame) noexcept {
  const bool search = (actions & action::search_phase) != 0;
  if (version != 1 || header == nullptr || frame == nullptr) {
    return search ? reason::fatal_phase1_error : reason::fatal_phase2_error;
  }
  record* r = vtr::cxxabi::is_native(header) ? vtr::cxxabi::record_of(header) : nullptr;
  if (r != nullptr && actions == (action::cleanup_phase | action::handler_frame)) {
    return install(frame, header, r->switch_value, r->landing_pad);
  }
  const word lsda = _Unwind_GetLanguageSpecificData(frame);
  if (lsda == 0) {
    return reason::continue_unwind;
  }
  int exact = 0;
  word ip = _Unwind_GetIPInfo(frame, &exact);
  if (exact == 0) {
    --ip; // a return address: the call is the instruction before it
  }
  record* primary = r != nullptr ? vtr::cxxabi::primary_of(r) : nullptr;
  type_matcher matcher(primary != nullptr ? static_cast<const std::type_info*>(primary->type)
                                          : nullptr,
                       primary != nullptr ? vtr::cxxabi::object_of(primary) : nullptr);
  const vtr::unwind::direct_memory<word> memory;
  const auto d = vtr::cxxabi::decide(vtr::cxxabi::except_table(), lsda,
                                     _Unwind_GetRegionStart(frame), ip,
                                     (actions & action::force_unwind) == 0, matcher, memory);
  if (!d) {
    return search ? reason::fatal_phase1_error : reason::fatal_phase2_error;
  }
  if (d->what == found::terminate) {
    __cxxabiv1::__cxa_call_terminate(header);
  }
  if (search) {
    if (d->what != found::handler) {
      return reason::continue_unwind;
    }
    if (r != nullptr) {
      r->switch_value = static_cast<int>(d->switch_value);
      r->landing_pad = d->landing_pad;
      r->adjusted = matcher.adjusted();
    }
    return reason::handler_found;
  }
  const bool forced = (actions & action::force_unwind) != 0;
  if (d->what == found::handler && (forced || (actions & action::handler_frame) != 0)) {
    // A forced unwind's catch (...), or a foreign exception's handler (a native one's was
    // cached in the search phase).
    return install(frame, header, d->switch_value, d->landing_pad);
  }
  if ((actions & action::handler_frame) != 0) {
    return reason::fatal_phase2_error; // the handler the search found is gone
  }
  if (d->what == found::cleanup) {
    return install(frame, header, 0, d->landing_pad);
  }
  // A handler the search phase passed over (a broken table): the unwind cannot go on.
  return d->what == found::handler ? reason::fatal_phase2_error : reason::continue_unwind;
}
