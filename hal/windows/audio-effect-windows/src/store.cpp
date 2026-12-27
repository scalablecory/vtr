// The settings of an effect in Windows' store; contracts in store.hpp.
#include "store.hpp"

#include <cstddef>

namespace vtr::audio_effect::windows {
namespace {
// Leaves `out` as it is when nothing is stored that `write_settings` could have written there for
// an effect: another type, no number, or one that lies outside of the stops.
struct stops {
  double least = 0, most = 1;
};
HRESULT read_one(IPropertyStore& from, const PROPERTYKEY& key, bool is_switch, double& out,
                 stops between = {}) {
  PROPVARIANT value;
  PropVariantInit(&value);
  const HRESULT got = from.GetValue(key, &value);
  if (FAILED(got))
    return got;
  if (is_switch && value.vt == VT_BOOL)
    out = value.boolVal != VARIANT_FALSE ? 1 : 0;
  else if (!is_switch && value.vt == VT_R8 && value.dblVal >= between.least &&
           value.dblVal <= between.most)
    out = value.dblVal;
  PropVariantClear(&value);
  return S_OK;
}
} // namespace

settings_state::settings_state(std::span<const host::dial> dials) {
  knobs.reserve(dials.size());
  for (const auto& each : dials)
    knobs.push_back(each.first);
}

HRESULT read_settings(IAudioSystemEffectsPropertyStore& store, const GUID& id,
                      std::span<const host::dial> dials, settings_state& out) {
  reference<IPropertyStore> user;
  if (const HRESULT opened = store.OpenUserPropertyStore(STGM_READ, user.out()); FAILED(opened))
    return opened;
  settings_state is(dials);
  double on = 1;
  if (const HRESULT got = read_one(*user, {id, on_key}, true, on); FAILED(got))
    return got;
  is.on = on != 0;
  if (const HRESULT got = read_one(*user, {id, strength_key}, false, is.strength); FAILED(got))
    return got;
  for (std::size_t i = 0; i < dials.size(); ++i)
    if (const HRESULT got =
            read_one(*user, {id, first_knob_key + dials[i].place}, dials[i].is_switch, is.knobs[i],
                     {dials[i].least, dials[i].most});
        FAILED(got))
      return got;
  out = std::move(is);
  return S_OK;
}

HRESULT write_settings(IAudioSystemEffectsPropertyStore& store, const GUID& id,
                       std::span<const change> changes) noexcept {
  reference<IPropertyStore> user;
  if (const HRESULT opened = store.OpenUserPropertyStore(STGM_READWRITE, user.out());
      FAILED(opened))
    return opened;
  for (const change& each : changes) {
    PROPVARIANT value;
    PropVariantInit(&value);
    if (each.is_switch) {
      value.vt = VT_BOOL;
      value.boolVal = each.value != 0 ? VARIANT_TRUE : VARIANT_FALSE;
    } else {
      value.vt = VT_R8;
      value.dblVal = each.value;
    }
    if (const HRESULT set = user->SetValue({id, each.key}, value); FAILED(set))
      return set;
  }
  return user->Commit();
}

HRESULT write_mark(IAudioSystemEffectsPropertyStore& store, const GUID& id) noexcept {
  reference<IPropertyStore> now;
  if (const HRESULT opened = store.OpenVolatilePropertyStore(STGM_READWRITE, now.out());
      FAILED(opened))
    return opened;
  PROPVARIANT value;
  PropVariantInit(&value);
  value.vt = VT_FILETIME;
  GetSystemTimeAsFileTime(&value.filetime);
  const HRESULT set = now->SetValue({id, mark_key}, value);
  return FAILED(set) ? set : now->Commit();
}

std::uint64_t read_mark(IAudioSystemEffectsPropertyStore& store, const GUID& id) noexcept {
  reference<IPropertyStore> now;
  PROPVARIANT value;
  PropVariantInit(&value);
  if (FAILED(store.OpenVolatilePropertyStore(STGM_READ, now.out())) ||
      FAILED(now->GetValue({id, mark_key}, &value)))
    return 0;
  const FILETIME when = value.vt == VT_FILETIME ? value.filetime : FILETIME{};
  PropVariantClear(&value);
  return std::uint64_t{when.dwHighDateTime} << 32 | when.dwLowDateTime;
}
} // namespace vtr::audio_effect::windows
