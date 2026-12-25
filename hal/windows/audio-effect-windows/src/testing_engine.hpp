// What is inside of `testing::engine` (vtr/audio_effect/testing/engine.hpp), for its two
// sources and for this library's own tests.
#pragma once
#include "media_type.hpp"
#include "testing_fakes.hpp"
#include "testing_watch.hpp"
#include "windows.hpp"

#include <vtr/audio_effect/testing/engine.hpp>

namespace vtr::audio_effect::testing {
using get_class = HRESULT(__stdcall*)(REFCLSID, REFIID, void**);

// The engine's object around an effect's, whose own IUnknown is `inner`.
struct around final : counted<IUnknown> {
  windows::reference<IUnknown> inner;
  STDMETHODIMP QueryInterface(REFIID iid, void** out) override {
    if (iid == __uuidof(IUnknown))
      return counted::QueryInterface(iid, out);
    return inner->QueryInterface(iid, out);
  }
};

struct engine::inside {
  // Makes the object of the class `id` from `factory`, which is in `code`. Throws as
  // `engine`'s constructors do.
  inside(HMODULE code, get_class factory, const GUID& id);
  ~inside();

  template <class Face>
  windows::reference<Face> face() const {
    windows::reference<Face> made;
    (void)object.inner->QueryInterface(__uuidof(Face), made.any());
    return made;
  }

  GUID id;
  fake_device device;
  fake_devices devices;
  fake_log log;
  fake_services services;
  import_watch watch;
  bool watching = true;
  around object;
  // Faces of the object, by the object around it.
  windows::reference<IAudioProcessingObject> apo;
  windows::reference<IAudioProcessingObjectRT> rt;
  windows::reference<IAudioProcessingObjectConfiguration> configuration;
  windows::reference<IAudioSystemEffects3> effects;
  windows::reference<IAudioProcessingObjectNotifications> notifications;
  unsigned channels = 0;    // of the sound that plays, or 0
  unsigned most_frames = 0; // of a block of it
  HMODULE dll = nullptr;    // to be let go of in the end, or null
};
} // namespace vtr::audio_effect::testing
