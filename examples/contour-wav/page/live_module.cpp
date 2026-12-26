// The module of the page's player and chart: live.hpp behind functions of numbers. player.js
// calls it in the browser's audio thread, and the page has one of its own for the chart.
#include "live.hpp"
#include <vtr/wasm/module.hpp>

namespace {
constinit vtr::wasm::text_buffer<64> shared;
constinit std::optional<wav_app::live> player;
constinit std::optional<wav_app::curve> shape;
constinit float sound[wav_app::live::most_channels][wav_app::live::block]{};
constinit float lately[wav_app::live::memory_for(192000, wav_app::live::most_channels)]{};
constinit unsigned count = 0; // of the player's channels
// Each pitch of the chart and what it gets, in turn.
constinit double points[2 * 256]{};

wav_app::knobs turned(double strength, double bass_db, double treble_db, int hold) noexcept {
  return {.strength = strength,
          .enhancer = {.bass_db = bass_db, .treble_db = treble_db, .hold = hold != 0}};
}
wav_app::live& playing() noexcept {
  VTR_ASSERT(player.has_value()); // `start` comes first
  return *player;
}
} // namespace

VTR_WASM_TEXT(shared)

// 0 when Contour does not take such a sound, or a knob is no number.
VTR_WASM_EXPORT(start)
int start(double rate, unsigned channels, double strength, double bass_db, double treble_db,
          int hold) {
  player = wav_app::live::of(rate, channels, turned(strength, bass_db, treble_db, hold), lately);
  count = channels;
  return player.has_value();
}
VTR_WASM_EXPORT(set) int set(double strength, double bass_db, double treble_db, int hold) {
  return playing().set(turned(strength, bass_db, treble_db, hold));
}
// A `wav_app::voice`: 0 the song as it is, 1 with Contour, 2 with the ordinary boost.
VTR_WASM_EXPORT(hear) void hear(unsigned which) {
  VTR_ASSERT(which <= 2);
  playing().hear(static_cast<wav_app::voice>(which));
}
VTR_WASM_EXPORT(bass_db) double bass_db() { return playing().bass_db(); }
VTR_WASM_EXPORT(make_room) void make_room(double db) { playing().make_room(db); }
VTR_WASM_EXPORT(room_db) double room_db() { return playing().room_db(); }
VTR_WASM_EXPORT(held_db) double held_db() { return playing().held_db(); }
// Where the block of a channel is, 128 numbers of 32 bits: `play` takes them from there and leaves
// what is heard there.
VTR_WASM_EXPORT(sound_at) float* sound_at(unsigned channel) {
  VTR_ASSERT(channel < wav_app::live::most_channels);
  return sound[channel];
}
// The answer and `most` are those of `live::process`: how many blocks it was the work of.
VTR_WASM_EXPORT(play) unsigned play(unsigned most) {
  const std::array<wav_app::live::sound, 2> both{sound[0], sound[1]};
  return playing().process(std::span(both).first(count), most);
}

// The chart: the pitches go to `points_at`, numbers of 64 bits, each with a place after it for its
// decibels, which `draw` writes. `shape_of` as `start`.
VTR_WASM_EXPORT(shape_of)
int shape_of(double rate, double strength, double bass_db, double treble_db) {
  shape = wav_app::curve::of(rate, turned(strength, bass_db, treble_db, 0));
  return shape.has_value();
}
// The pitch in the bass that is raised the most, 0 when none is.
VTR_WASM_EXPORT(top_hz) double top_hz() {
  VTR_ASSERT(shape.has_value());
  return shape->top_hz().value_or(0);
}
// How far `hold` turns down a bass that is so loud, 0 or less.
VTR_WASM_EXPORT(held_at) double held_at(double loud_db) {
  VTR_ASSERT(shape.has_value());
  return shape->held_at(loud_db);
}
// How far the player has to turn the song down for these knobs, for `make_room`.
VTR_WASM_EXPORT(room_for) double room_for(double file_peak, double peak) {
  VTR_ASSERT(shape.has_value());
  return shape->room_for(file_peak, peak);
}
VTR_WASM_EXPORT(points_at) double* points_at() { return points; }
// How far `hold` turns the bass down at the most, below 0.
VTR_WASM_EXPORT(most_held_db) double most_held_db() {
  return -vtr::contour::held_bass().how.most.value;
}
VTR_WASM_EXPORT(draw) void draw(unsigned pitches, double held_db) {
  VTR_ASSERT(shape && pitches <= std::size(points) / 2);
  for (unsigned i = 0; i < pitches; ++i)
    points[2 * i + 1] = shape->db(points[2 * i], held_db);
}
// The same for the ordinary boost that is as strong.
VTR_WASM_EXPORT(draw_boost) void draw_boost(unsigned pitches) {
  VTR_ASSERT(shape && pitches <= std::size(points) / 2);
  const auto boost = shape->plain();
  for (unsigned i = 0; i < pitches; ++i)
    points[2 * i + 1] = boost.db(points[2 * i]);
}
