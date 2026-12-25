// What Windows finds in an effect's DLL: the class factory, and whether the DLL may go. An
// effect's DLL exports these two (audio_effect.cmake).
#include "effect_object.hpp"

namespace vtr::audio_effect::windows {
namespace {
// Without a count or a state of its own: it lives as long as the DLL.
class class_factory final : public IClassFactory {
public:
  STDMETHODIMP QueryInterface(REFIID iid, void** out) noexcept override {
    if (out == nullptr)
      return E_POINTER;
    const bool mine = iid == __uuidof(IUnknown) || iid == __uuidof(IClassFactory);
    *out = mine ? this : nullptr;
    return mine ? S_OK : E_NOINTERFACE;
  }
  STDMETHODIMP_(ULONG) AddRef() noexcept override { return 2; }
  STDMETHODIMP_(ULONG) Release() noexcept override { return 1; }
  STDMETHODIMP CreateInstance(IUnknown* outer, REFIID iid, void** out) noexcept override {
    if (out == nullptr)
      return E_POINTER;
    *out = nullptr;
    // COM's rule: an object that puts itself around this one asks for the inner IUnknown.
    if (outer != nullptr && iid != __uuidof(IUnknown))
      return CLASS_E_NOAGGREGATION;
    return guarded([&] {
      auto* const made = new effect_object(outer);
      const HRESULT got = made->own()->QueryInterface(iid, out);
      made->own()->Release();
      return got;
    });
  }
  STDMETHODIMP LockServer(BOOL lock) noexcept override {
    alive += lock != FALSE ? 1 : -1;
    return S_OK;
  }
};
constinit class_factory the_factory;
} // namespace
} // namespace vtr::audio_effect::windows

// combaseapi.h declares both.
HRESULT __stdcall DllGetClassObject(REFCLSID id, REFIID iid, void** out) {
  using namespace vtr::audio_effect;
  if (out == nullptr)
    return E_POINTER;
  *out = nullptr;
  return id == windows::guid_of(host::the_effect.id) ? windows::the_factory.QueryInterface(iid, out)
                                                     : CLASS_E_CLASSNOTAVAILABLE;
}
HRESULT __stdcall DllCanUnloadNow() {
  return vtr::audio_effect::windows::alive == 0 ? S_OK : S_FALSE;
}
