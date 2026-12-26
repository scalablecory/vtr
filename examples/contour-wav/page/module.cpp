// The module of the page: visitor.hpp behind functions of numbers. worker.js calls them, in a
// thread of its own, and gives the module the file's bytes and takes the result's.
#include "visitor.hpp"
#include <new>
#include <vtr/core/panic.hpp>
#include <vtr/wasm/module.hpp>

// Fills `count` bytes at `to` with those of the file from `at` on. Not 0 when they are there.
VTR_WASM_IMPORT(read) int page_read(double at, void* to, unsigned count);
// Takes `count` bytes of the result, the next ones. Not 0 when there is room.
VTR_WASM_IMPORT(write) int page_write(const void* from, unsigned count);

namespace {
struct chosen_file {
  bool read(std::uint64_t at, std::span<std::byte> into) const noexcept {
    return page_read(static_cast<double>(at), into.data(), static_cast<unsigned>(into.size())) != 0;
  }
};
struct result_file {
  std::expected<std::size_t, int> write(std::span<const std::byte> bytes) const noexcept {
    if (!page_write(bytes.data(), static_cast<unsigned>(bytes.size())))
      return std::unexpected(1);
    return bytes.size();
  }
};
using file_visitor = wav_app::visitor<chosen_file>;

constinit vtr::wasm::text_buffer<512> shared;
// `open` makes a visitor here, over the one before, which has nothing to give back. As a global
// it would put its 200 KB into the module's file.
alignas(file_visitor) constinit std::byte place[sizeof(file_visitor)]{};
constinit file_visitor* made = nullptr;

file_visitor& visitor() noexcept {
  VTR_ASSERT(made != nullptr); // `open` comes first
  return *made;
}
wav_app::knobs turned(double strength, double bass_db, double treble_db, int hold) noexcept {
  return {.strength = strength,
          .enhancer = {.bass_db = bass_db, .treble_db = treble_db, .hold = hold != 0}};
}
} // namespace

VTR_WASM_TEXT(shared)

// The three steps. 0 when `said` has a sentence for the visitor.
VTR_WASM_EXPORT(open) int open(double size) {
  made = new (place) file_visitor(chosen_file{});
  return visitor().open(static_cast<std::uint64_t>(size));
}
// `with` is a `wav_app::voice`: 1 Contour, 2 the ordinary boost.
VTR_WASM_EXPORT(measure)
int measure(double strength, double bass_db, double treble_db, int hold, int with) {
  return visitor().measure(turned(strength, bass_db, treble_db, hold),
                           static_cast<wav_app::voice>(with));
}
// Instead of `measure`, with the `peak` that it gave for the same.
VTR_WASM_EXPORT(set_peak) void set_peak(double peak) { visitor().set_peak(peak); }
VTR_WASM_EXPORT(apply)
int apply(double strength, double bass_db, double treble_db, int hold, int with) {
  result_file out;
  return visitor().apply(turned(strength, bass_db, treble_db, hold), out,
                         static_cast<wav_app::voice>(with));
}
VTR_WASM_EXPORT(said) unsigned said(unsigned) { return shared.answer(visitor().said()); }
// The sentence for a browser that takes no more of the result.
VTR_WASM_EXPORT(no_room) unsigned no_room(unsigned) { return shared.answer(file_visitor::no_room); }

VTR_WASM_EXPORT(rate) double rate() { return visitor().form().sample_rate; }
VTR_WASM_EXPORT(channels) double channels() { return visitor().form().channels; }
VTR_WASM_EXPORT(seconds) double seconds() { return visitor().seconds(); }
VTR_WASM_EXPORT(bits) double bits() { return visitor().bits(); }
VTR_WASM_EXPORT(turned_db) double turned_db() { return visitor().turned_db(); }
VTR_WASM_EXPORT(peak) double peak() { return visitor().peak(); }
VTR_WASM_EXPORT(file_peak) double file_peak() { return visitor().file_peak(); }
// How far the treble goes at this file's rate; the bass goes as far at any.
VTR_WASM_EXPORT(most_treble_db) double most_treble_db() {
  const auto knobs = vtr::contour::range(rate());
  return knobs ? knobs->treble_db.most : 0;
}
