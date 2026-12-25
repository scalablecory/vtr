// What a module links that throws or catches: a name that nothing defines, so that the linker
// says why there is no module. A module that does neither takes nothing from here.
//
// Decision 0238 item 3 describes the runtime that would stand in this place.
#include <cstddef>

extern "C" {
// The linker prints the whole name.
[[noreturn]] void
this_module_throws_or_catches_and_exceptions_are_not_built_for_wasm_yet_see_decision_0238();

// The structure through which a landing pad asks for its handler. The compiler names it.
int __wasm_lpad_context[3];

#define VTR_NOT_YET(signature)                                                                     \
  signature {                                                                                      \
    this_module_throws_or_catches_and_exceptions_are_not_built_for_wasm_yet_see_decision_0238();   \
  }
VTR_NOT_YET(void* __cxa_allocate_exception(std::size_t))
VTR_NOT_YET(void __cxa_throw(void*, void*, void (*)(void*)))
VTR_NOT_YET(void __cxa_rethrow())
VTR_NOT_YET(void* __cxa_begin_catch(void*))
VTR_NOT_YET(void __cxa_end_catch())
VTR_NOT_YET(int _Unwind_CallPersonality(void*))
}
