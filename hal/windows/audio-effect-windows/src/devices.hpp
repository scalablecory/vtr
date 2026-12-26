// How the outputs and the installed effects are read, apart from where Windows has them, so that
// a test can read others (vtr/audio_effect/output.hpp).
#pragma once
#include "windows.hpp"

#include <vector>
#include <vtr/audio_effect/output.hpp>

namespace vtr::audio_effect::windows {
// A key of the registry, closed when it goes. Only ever opened for reading.
class registry_key {
public:
  registry_key() = default;
  registry_key(registry_key&& from) noexcept : key_(std::exchange(from.key_, nullptr)) {}
  registry_key& operator=(registry_key&&) = delete;
  ~registry_key() {
    if (key_ != nullptr)
      RegCloseKey(key_);
  }
  HKEY* out() noexcept { return &key_; }
  HKEY get() const noexcept { return key_; }

private:
  HKEY key_ = nullptr;
};

// Windows' text as UTF-8, and back.
std::string utf8(const wchar_t* text);
std::wstring wide(const std::string& text);

// Windows' own list of outputs. COM need not be set up. Throws as `outputs`.
reference<IMMDeviceEnumerator> devices();

// The outputs that `from` has. One that goes away meanwhile is left out. Throws as `outputs`.
std::vector<output> read_outputs(IMMDeviceEnumerator& from);

// The settings' store for the effect `id`, on the output that Windows calls `output_id`, with a
// reference for the caller. Throws as `settings(const output&)`, but does not ask whether the
// effect is installed.
IAudioSystemEffectsPropertyStore* open_store(IMMDeviceEnumerator& from,
                                             const std::string& output_id, const GUID& id);
// Forgets what programs stored for the effect `id`, on every output that has a store for it, also
// on those that are not connected, where Windows opens it. While the effect is installed: without
// its keys nothing opens the store. Throws as `outputs`; an output that refuses is passed over.
void forget_settings(IMMDeviceEnumerator& from, const GUID& id);

// Whether AudioEngine\AudioProcessingObjects below `root` has the effect `id`.
bool lists_effect(HKEY root, const GUID& id) noexcept;
// Where installed effects are listed: a key for each software component of the class
// AudioProcessingObject, as an effect pack is one, and the classes of the whole computer.
std::vector<registry_key> effect_lists();
} // namespace vtr::audio_effect::windows
