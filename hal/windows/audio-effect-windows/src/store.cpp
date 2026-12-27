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
// A number that need not be there, from 0 to `most_told_room`.
HRESULT read_room(IPropertyStore& from, const PROPERTYKEY& key,
                  std::optional<audio::decibels>& out) {
  double is = -1;
  const HRESULT got = read_one(from, key, false, is, {0, most_told_room});
  out = is >= 0 ? std::optional(audio::decibels(is)) : std::nullopt;
  return got;
}
// Times, in 100 ns since 1601. 0 is none.
HRESULT set_time(IPropertyStore& to, const PROPERTYKEY& key, std::uint64_t time) noexcept {
  PROPVARIANT value;
  PropVariantInit(&value);
  value.vt = VT_FILETIME;
  value.filetime = {.dwLowDateTime = static_cast<DWORD>(time),
                    .dwHighDateTime = static_cast<DWORD>(time >> 32)};
  return to.SetValue(key, value);
}
std::uint64_t get_time(IPropertyStore& from, const PROPERTYKEY& key) noexcept {
  PROPVARIANT value;
  PropVariantInit(&value);
  if (FAILED(from.GetValue(key, &value)))
    return 0;
  const FILETIME when = value.vt == VT_FILETIME ? value.filetime : FILETIME{};
  PropVariantClear(&value);
  return std::uint64_t{when.dwHighDateTime} << 32 | when.dwLowDateTime;
}
HRESULT set_number(IPropertyStore& to, const PROPERTYKEY& key, double number) noexcept {
  PROPVARIANT value;
  PropVariantInit(&value);
  value.vt = VT_R8;
  value.dblVal = number;
  return to.SetValue(key, value);
}
std::uint64_t time_of_now() noexcept {
  FILETIME now;
  GetSystemTimeAsFileTime(&now);
  return std::uint64_t{now.dwHighDateTime} << 32 | now.dwLowDateTime;
}
// What one effect answers, from `first_answer_key` on for each place.
enum answer_part : DWORD { answered, left, less, needed, answer_parts };
constexpr DWORD answer_key(unsigned place, answer_part part) noexcept {
  return first_answer_key + place * answer_parts + part;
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
  if (const HRESULT got = read_room(*user, {id, needed_key}, is.needed); FAILED(got))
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
    value.vt = VT_BOOL;
    value.boolVal = each.value != 0 ? VARIANT_TRUE : VARIANT_FALSE;
    const PROPERTYKEY key{id, each.key};
    const HRESULT set =
        each.is_switch ? user->SetValue(key, value) : set_number(*user, key, each.value);
    if (FAILED(set))
      return set;
  }
  return user->Commit();
}

HRESULT write_mark(IAudioSystemEffectsPropertyStore& store, const GUID& id) noexcept {
  reference<IPropertyStore> now;
  if (const HRESULT opened = store.OpenVolatilePropertyStore(STGM_READWRITE, now.out());
      FAILED(opened))
    return opened;
  const HRESULT set = set_time(*now, {id, mark_key}, time_of_now());
  return FAILED(set) ? set : now->Commit();
}

std::uint64_t read_mark(IAudioSystemEffectsPropertyStore& store, const GUID& id) noexcept {
  reference<IPropertyStore> now;
  return FAILED(store.OpenVolatilePropertyStore(STGM_READ, now.out()))
             ? 0
             : get_time(*now, {id, mark_key});
}

HRESULT write_question(IAudioSystemEffectsPropertyStore& store, const GUID& id,
                       std::uint64_t& out) noexcept {
  reference<IPropertyStore> now;
  if (const HRESULT opened = store.OpenVolatilePropertyStore(STGM_READWRITE, now.out());
      FAILED(opened))
    return opened;
  const std::uint64_t before = get_time(*now, {id, question_key}), time = time_of_now();
  out = time == before ? time + 1 : time;
  const HRESULT set = set_time(*now, {id, question_key}, out);
  return FAILED(set) ? set : now->Commit();
}

std::uint64_t read_question(IAudioSystemEffectsPropertyStore& store, const GUID& id) noexcept {
  reference<IPropertyStore> now;
  return FAILED(store.OpenVolatilePropertyStore(STGM_READ, now.out()))
             ? 0
             : get_time(*now, {id, question_key});
}

HRESULT write_answer(IAudioSystemEffectsPropertyStore& store, const GUID& id, unsigned place,
                     std::uint64_t question, const room_now& is) noexcept {
  reference<IPropertyStore> now;
  if (const HRESULT opened = store.OpenVolatilePropertyStore(STGM_READWRITE, now.out());
      FAILED(opened))
    return opened;
  const struct {
    answer_part part;
    double value;
  } numbers[]{
      {left, is.left.value}, {less, is.less.value}, {needed, is.needed ? is.needed->value : -1}};
  for (const auto& each : numbers)
    if (const HRESULT set = set_number(*now, {id, answer_key(place, each.part)}, each.value);
        FAILED(set))
      return set;
  if (const HRESULT done = now->Commit(); FAILED(done))
    return done;
  const HRESULT set = set_time(*now, {id, answer_key(place, answered)}, question);
  return FAILED(set) ? set : now->Commit();
}

HRESULT read_answers(IAudioSystemEffectsPropertyStore& store, const GUID& id,
                     std::uint64_t question, std::vector<room_now>& out) {
  out.clear();
  reference<IPropertyStore> now;
  if (const HRESULT opened = store.OpenVolatilePropertyStore(STGM_READ, now.out()); FAILED(opened))
    return opened;
  for (unsigned place = 0; place < most_answers; ++place) {
    if (get_time(*now, {id, answer_key(place, answered)}) != question)
      continue;
    std::optional<audio::decibels> all[3];
    for (const auto part : {left, less, needed})
      if (const HRESULT got = read_room(*now, {id, answer_key(place, part)}, all[part - left]);
          FAILED(got))
        return got;
    if (all[0] && all[1])
      out.push_back({.left = *all[0], .less = *all[1], .needed = all[2]});
  }
  return S_OK;
}
} // namespace vtr::audio_effect::windows
