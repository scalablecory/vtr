// What page/curve_ink.js calls to have its curves drawn: picture.hpp behind functions of numbers.
// The page puts the places of a curve into `places_at`, x and y in turn, and says what they are.
#include <cstddef>
#include <cstdint>
#include <span>

#include <vtr/wasm/module.hpp>

#include "picture.hpp"

namespace {
namespace raster = vtr::raster;
constexpr std::size_t most_edges = 1 << 16, most_places = 2048;
constinit ink::picture picture;
constinit raster::place places[most_places]{};
constinit std::size_t held = 0; // bytes of `memory`
constinit std::byte* memory = nullptr;

// The memory's end moves up, a page of 64 KiB at a time. A picture larger than those before it
// takes new pages behind the old ones when nobody else took any, as is so here.
std::byte* pages(std::size_t bytes) noexcept {
  constexpr std::size_t page = 65536;
  if (bytes > held) {
    const std::size_t more = (bytes - held + page - 1) / page;
    const std::size_t before = __builtin_wasm_memory_grow(0, more);
    if (before == static_cast<std::size_t>(-1))
      return nullptr;
    if (memory == nullptr)
      memory = reinterpret_cast<std::byte*>(before * page);
    held += more * page;
  }
  __builtin_memset(memory, 0, bytes);
  return memory;
}
std::span<const raster::place> taken(unsigned from, unsigned count) noexcept {
  VTR_ASSERT(from <= most_places && count <= most_places - from);
  return std::span<const raster::place>(places).subspan(from, count);
}
void stroke(raster::shape& of, unsigned count, double width, int round, double on,
            double off) noexcept {
  of.stroke(taken(0, count), static_cast<float>(width),
            round ? raster::ends::round : raster::ends::flat,
            {static_cast<float>(on), static_cast<float>(off)});
}
} // namespace

// 0 when the picture is too large, or there is no memory for it; the one before is then gone.
VTR_WASM_EXPORT(size) int size(int width, int height) {
  constexpr int most = ink::picture::most_side;
  if (width < 1 || height < 1 || width > most || height > most)
    return 0;
  const std::size_t bytes = ink::picture::bytes_for(width, height, most_edges);
  std::byte* const at = pages(bytes);
  if (at == nullptr)
    return 0;
  picture.size(width, height, {at, bytes});
  return 1;
}
VTR_WASM_EXPORT(clip) void clip(double left, double top, double right, double bottom) {
  picture.clip({static_cast<float>(left), static_cast<float>(top), static_cast<float>(right),
                static_cast<float>(bottom)});
}
VTR_WASM_EXPORT(ground) void ground(unsigned color) { picture.ground(color); }
VTR_WASM_EXPORT(line) void line(int upright, double from, double to, unsigned color) {
  picture.line(upright != 0, static_cast<float>(from), static_cast<float>(to), color);
}
// After the ground and its lines: empties the middle. The paint is that of the area.
VTR_WASM_EXPORT(prepare) void prepare(unsigned color, double strength) {
  picture.prepare({.color = color, .strength = static_cast<float>(strength)});
}
VTR_WASM_EXPORT(places_at) raster::place* places_at() { return places; }
VTR_WASM_EXPORT(most_places_held) unsigned most_places_held() { return most_places; }

// A stroke of the shape in hand, the topmost.
VTR_WASM_EXPORT(clear) void clear() { picture.over().clear(); }
VTR_WASM_EXPORT(add)
void add(unsigned count, double width, int round, double on, double off) {
  stroke(picture.over(), count, width, round, on, off);
}
// Puts the shape in hand among those in the middle, and takes a new one.
// Those that were there at `settle` stay at `clear_middle`.
VTR_WASM_EXPORT(settle) void settle() { picture.settle(); }
VTR_WASM_EXPORT(clear_middle) void clear_middle() { picture.clear_middle(); }
VTR_WASM_EXPORT(lay) int lay(unsigned color, double strength) {
  const bool whole = picture.over().fits();
  picture.lay(picture.over(), {.color = color, .strength = static_cast<float>(strength)});
  picture.over().clear();
  return whole;
}
// The lowest shape: the area between the first `count` places and as many behind them.
VTR_WASM_EXPORT(area) void area(unsigned count) {
  picture.under().clear();
  picture.under().between(taken(0, count), taken(count, count));
}
// Draws the area, the middle and the shape in hand, as picture::draw has it for the columns. 0 when
// one of the shapes had more edges than fit.
VTR_WASM_EXPORT(draw) int draw(unsigned color, double strength, int begin, int end) {
  picture.draw({.color = color, .strength = static_cast<float>(strength)}, begin, end);
  return picture.under().fits() && picture.over().fits();
}
// Where that changed the pixels: 0 left, 1 right, 2 top, 3 bottom.
VTR_WASM_EXPORT(changed) int changed(int side) {
  const auto& area = picture.changed();
  return side == 0 ? area.left : side == 1 ? area.right : side == 2 ? area.top : area.bottom;
}
VTR_WASM_EXPORT(pixels_at) const std::uint32_t* pixels_at() { return picture.pixels().data(); }
