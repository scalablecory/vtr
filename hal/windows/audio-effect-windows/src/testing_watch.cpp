// The watch over a DLL's imports; contract in testing_watch.hpp.
#include "testing_watch.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace vtr::audio_effect::testing {
namespace {
constexpr std::size_t most_names = 512; // those beyond it are called "another function"
constinit import_watch* armed = nullptr;
constinit const char* names[most_names + 1]{};
constinit thread_local bool in_audio_call = false; // on the thread that armed the watch
constinit thread_local bool in_when_called = false;

[[noreturn]] void end_with(const char* name) {
  armed->disarm();
  std::printf("the audio call must not call Windows, and it called %s\n",
              name != nullptr ? name : "another function");
  std::fflush(stdout);
  std::_Exit(3);
}
// Stands in for the import at `Place`. It never returns, so its arguments do not matter.
template <std::size_t Place>
[[noreturn]] void called() {
  end_with(names[Place]);
}
template <std::size_t... Place>
constexpr auto stand_ins(std::index_sequence<Place...>) {
  return std::array<void (*)(), sizeof...(Place)>{called<Place>...};
}
constexpr auto all_called = stand_ins(std::make_index_sequence<most_names + 1>());
} // namespace

std::function<void(const char*)> when_called;
void called_through(const char* method) {
  if (in_audio_call)
    end_with(method);
  if (!when_called || in_when_called)
    return;
  in_when_called = true;
  when_called(method);
  in_when_called = false;
}

import_watch::import_watch(HMODULE of) {
  auto* const base = reinterpret_cast<unsigned char*>(of);
  const auto* const dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
  const auto* const head = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
  const auto& directory = head->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
  if (directory.Size == 0)
    return;
  for (const auto* dll =
           reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + directory.VirtualAddress);
       dll->Name != 0; ++dll) {
    const auto* wanted = reinterpret_cast<const IMAGE_THUNK_DATA*>(base + dll->OriginalFirstThunk);
    auto* place = reinterpret_cast<void**>(base + dll->FirstThunk);
    for (; wanted->u1.AddressOfData != 0; ++wanted, ++place) {
      const char* name = nullptr;
      if (!IMAGE_SNAP_BY_ORDINAL(wanted->u1.Ordinal))
        name = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + wanted->u1.AddressOfData)->Name;
      DWORD before = 0;
      if (VirtualProtect(place, sizeof *place, PAGE_READWRITE, &before) != 0)
        all_.push_back({place, *place, name});
    }
  }
}

void import_watch::arm() noexcept {
  if (std::exchange(armed_, true))
    return;
  armed = this;
  for (std::size_t i = 0; i < all_.size(); ++i) {
    const std::size_t place = std::min(i, most_names);
    names[place] = place < most_names ? all_[i].name : nullptr;
    *all_[i].place = reinterpret_cast<void*>(all_called[place]);
  }
  in_audio_call = true;
}
void import_watch::disarm() noexcept {
  if (!std::exchange(armed_, false))
    return;
  for (const imported& each : all_)
    *each.place = each.function;
  armed = nullptr;
  in_audio_call = false;
}
} // namespace vtr::audio_effect::testing
