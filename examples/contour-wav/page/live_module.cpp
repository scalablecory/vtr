// The module of the page's player and pictures: live.hpp behind functions of numbers. player.js
// calls it in the browser's audio thread, and the page has one of its own for the pictures.
#include "live.hpp"
#include <vtr/wasm/module.hpp>

namespace {
constinit vtr::wasm::text_buffer<64> shared;
constinit std::optional<wav_app::live> player;
constinit std::optional<wav_app::curve> shape;
constinit float sound[wav_app::live::most_channels][wav_app::live::block]{};
constinit float lately[wav_app::live::memory_for(192000, wav_app::live::most_channels)]{};
constinit unsigned count = 0; // of the player's channels
// Each pitch of a picture and what it gets, in turn.
constinit double points[2 * 400]{};

wav_app::live& playing() noexcept {
  VTR_ASSERT(player.has_value()); // `start` comes first
  return *player;
}
} // namespace

VTR_WASM_TEXT(shared)

// 0 when Contour does not take such a sound, or a knob is no number.
VTR_WASM_EXPORT(start)
int start(double rate, unsigned channels, double bass, double treble, double movement) {
  player = wav_app::live::of(rate, channels, {.bass = bass, .treble = treble, .movement = movement},
                             lately);
  count = channels;
  return player.has_value();
}
VTR_WASM_EXPORT(set) int set(double bass, double treble, double movement) {
  return playing().set({.bass = bass, .treble = treble, .movement = movement});
}
// Where the bass knob is just now, for `move`.
VTR_WASM_EXPORT(place) double place() { return playing().place(); }
// A `wav_app::voice`: 0 the song as it is, 1 with Contour, 2 with the ordinary boost.
VTR_WASM_EXPORT(hear) void hear(unsigned which) {
  VTR_ASSERT(which <= 2);
  playing().hear(static_cast<wav_app::voice>(which));
}
// A `wav_app::level`: 0 the steady one, as at first, 1 the loud one.
VTR_WASM_EXPORT(choose) void choose(unsigned which) {
  VTR_ASSERT(which <= 1);
  playing().choose(static_cast<wav_app::level>(which));
}
VTR_WASM_EXPORT(make_room) void make_room(double db) { playing().make_room(db); }
VTR_WASM_EXPORT(room_db) double room_db() { return playing().room_db(); }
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

// The pictures: the pitches go to `points_at`, numbers of 64 bits, each with a place after it for
// its decibels, which `draw` writes. `shape_of` as `start`.
VTR_WASM_EXPORT(shape_of) int shape_of(double rate, double bass, double treble) {
  shape = wav_app::curve::of(rate, {.bass = bass, .treble = treble});
  return shape.has_value();
}
// The shape while the bass knob is at `to` by itself; the next `shape_of` is one at rest.
VTR_WASM_EXPORT(move) void move(double to) {
  VTR_ASSERT(shape.has_value());
  shape->move(to);
}
// The deepest place that it gets to, for `move`.
VTR_WASM_EXPORT(deepest) double deepest(double bass, double movement) {
  return vtr::contour::deepest_place({.bass = bass, .movement = movement});
}
// The pitch in the bass that is raised the most, 0 when none is.
VTR_WASM_EXPORT(top_hz) double top_hz() {
  VTR_ASSERT(shape.has_value());
  return shape->top_hz().value_or(0);
}
// The same for the treble.
VTR_WASM_EXPORT(treble_top_hz) double treble_top_hz() {
  VTR_ASSERT(shape.has_value());
  return shape->treble_top_hz().value_or(0);
}
VTR_WASM_EXPORT(points_at) double* points_at() { return points; }
VTR_WASM_EXPORT(draw) void draw(unsigned pitches) {
  VTR_ASSERT(shape && pitches <= std::size(points) / 2);
  for (unsigned i = 0; i < pitches; ++i)
    points[2 * i + 1] = shape->db(points[2 * i]);
}
// The same for the ordinary boost that is as strong.
VTR_WASM_EXPORT(draw_boost) void draw_boost(unsigned pitches) {
  VTR_ASSERT(shape && pitches <= std::size(points) / 2);
  const auto boost = shape->plain();
  for (unsigned i = 0; i < pitches; ++i)
    points[2 * i + 1] = boost.db(points[2 * i]);
}
