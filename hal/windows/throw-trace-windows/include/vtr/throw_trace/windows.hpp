// throw-trace's capture on Windows: functions of Microsoft's C++ runtime, replaced where the
// program is linked (decision 0230).
//
// A program linked with `vtr::throw-trace-capture` sends its calls of these to src/capture.cpp,
// those that the runtime and the C++ library make too, since both are linked statically:
//   _CxxThrowException               every throw: takes the stack, keeps it by the object
//   __DestructExceptionObject        the end of a caught exception: its record goes
//   __ExceptionPtrCurrentException   std::current_exception: the copy gets the same record
//   __ExceptionPtrRethrow            std::rethrow_exception, which throws a further copy
//   RaiseException                   tells that copy's address
//   __ExceptionPtrDestroy, -Assign   the last owner of a copy: its record goes
// The linker does it (lld-link's /wrap). A name that the runtime no longer has leaves an
// undefined symbol, so the program does not link; a runtime in a DLL is refused at compile
// time, since the calls inside it cannot be replaced.
//
// Any thread may throw, hold, rethrow and look up. Nothing is allocated. One lock guards the
// table of records; no code of the program's runs while it is held.
//
// An exception can end without the runtime's destroying it: its thread ends inside the
// handler, or something that is not of this program's runtime takes it (a handler in a DLL
// with a runtime of its own). An SEH `__except` of the program's does destroy it. The object
// was on the stack. So a throw first gives up the records of objects below it on the thread's
// stack, where nothing lives any more, and a thread that ends gives up those on its whole
// stack. A throw at the address of such an object replaces its record.
#pragma once

#include <cstddef>

namespace vtr::throw_trace::windows_runtime {

// The records in use, of `hosted_slots` (vtr/throw_trace/trace.hpp): one for each traced
// exception object that lives. For tests and for sizing.
[[nodiscard]] std::size_t records_in_use() noexcept;

} // namespace vtr::throw_trace::windows_runtime
