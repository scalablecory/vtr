// The pages of this DLL's own code; contract in locked_pages.hpp.
#include "locked_pages.hpp"

extern "C" IMAGE_DOS_HEADER __ImageBase; // the linker's: where this DLL begins

namespace vtr::audio_effect::windows {
namespace {
constinit lock users_lock;
constinit unsigned users = 0;         // both behind the lock: Windows does not count locks
constinit DWORD last = ERROR_SUCCESS; // of the pages that are locked now

template <class Each>
void for_each_section(const Each& each) noexcept {
  auto* const base = reinterpret_cast<unsigned char*>(&__ImageBase);
  const auto* const head = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + __ImageBase.e_lfanew);
  const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(head);
  for (unsigned i = 0; i < head->FileHeader.NumberOfSections; ++i, ++section)
    if ((section->Characteristics & IMAGE_SCN_MEM_DISCARDABLE) == 0)
      each(base + section->VirtualAddress, section->Misc.VirtualSize);
}
} // namespace

DWORD lock_pages(void* at, std::size_t bytes) noexcept {
  if (VirtualLock(at, bytes) != 0)
    return ERROR_SUCCESS;
  const DWORD why = GetLastError();
  SIZE_T least = 0, most = 0;
  if (why != ERROR_WORKING_SET_QUOTA ||
      GetProcessWorkingSetSize(GetCurrentProcess(), &least, &most) == 0)
    return why;
  // The pages, and one more for a start or an end in the middle of one. If another thread
  // raises it at the same moment, one of the two raises is lost, and the log says so.
  const SIZE_T more = bytes + 2 * 4096;
  if (SetProcessWorkingSetSize(GetCurrentProcess(), least + more, most + more) == 0 ||
      VirtualLock(at, bytes) == 0)
    return GetLastError();
  return ERROR_SUCCESS;
}

locked_code::locked_code() noexcept {
  const holding held(users_lock);
  if (users++ > 0)
    return;
  last = ERROR_SUCCESS;
  for_each_section([](void* at, std::size_t bytes) {
    if (const DWORD why = lock_pages(at, bytes); why != ERROR_SUCCESS)
      last = why;
  });
}
locked_code::~locked_code() {
  const holding held(users_lock);
  if (--users == 0)
    for_each_section([](void* at, std::size_t bytes) { VirtualUnlock(at, bytes); });
}
DWORD locked_code::lock_error() noexcept {
  const holding held(users_lock);
  return last;
}
} // namespace vtr::audio_effect::windows
