// For what catches every exception in a hosted program (a coroutine's end, a server around its
// handlers): a std::bad_alloc that arrives there ends the program, as out_of_memory does where
// vtr gives out the memory itself (decision 0295). The standard library throws one from any
// container:
//
//   } catch (const std::exception& thrown) {
//     vtr::end_on_bad_alloc(&thrown);
//     ...
//   }
//
// In an image both functions are empty: nothing in it throws one.
#pragma once

#include <exception>
#if __STDC_HOSTED__
#include <new>
#include <vtr/core/out_of_memory.hpp>
#endif

namespace vtr {

// Ends the program when `thrown` is a std::bad_alloc; null is none.
inline void end_on_bad_alloc([[maybe_unused]] const std::exception* thrown) noexcept {
#if __STDC_HOSTED__
  if (dynamic_cast<const std::bad_alloc*>(thrown) != nullptr)
    vtr::out_of_memory("operator new");
#endif
}

// Ends the program when the exception that is being handled is a std::bad_alloc. For a
// `catch (...)`, which has no object to ask: it throws the exception once more, and catches it.
// Outside a `catch` the program ends.
inline void end_on_bad_alloc() noexcept {
#if __STDC_HOSTED__
  try {
    throw;
  } catch (const std::bad_alloc&) {
    vtr::out_of_memory("operator new");
  } catch (...) { // NOLINT(bugprone-empty-catch): it stays the one that is being handled
  }
#endif
}

} // namespace vtr
