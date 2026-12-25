// The data libraries' templates, compiled freestanding for every no-OS preset, the 32-bit
// ones included: `json`, `uri` and `field-coding` as a program without a heap uses them
// (decision 0255).
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include <vtr/arena/arena.hpp>
#include <vtr/field_coding/writer.hpp>
#include <vtr/json/bind.hpp>
#include <vtr/json/members.hpp>
#include <vtr/json/memory.hpp>
#include <vtr/json/place.hpp>
#include <vtr/uri/encode.hpp>
#include <vtr/uri/mistake.hpp>
#include <vtr/uri/origin.hpp>

namespace {
namespace fc = vtr::field_coding;
namespace json = vtr::json;
namespace uri = vtr::uri;

struct reading {
  std::string_view sensor;
  float celsius = 0;
  std::span<const std::uint16_t> raw;
  std::optional<bool> stale;
  std::uint8_t channel = 1;
  static constexpr auto json =
      json::members(json::at_most(8, &reading::raw), json::or_default(&reading::channel));
};
static_assert(json::most_memory<reading>(1024) <= 1024 + 64);
static_assert(json::place_of("a\nb", 2) == json::place{2, 1});

std::size_t readings_kept(std::string_view text, vtr::alloc::arena& memory, std::span<char> out) {
  json::reader in(text);
  std::size_t kept = 0;
  if (!in.find("readings") || in.next() != json::token::begin_array)
    return 0;
  while (in.more())
    if (const auto next = json::read_next<reading>(in, memory))
      kept += next->raw.size();
  const auto whole = json::read<reading>(text, memory);
  json::basic_writer<json::buffer_sink, json::writer_options{.indent = 2}> w{
      json::buffer_sink{out}};
  json::write(w, whole ? *whole : reading{});
  return kept + w.out().size();
}

// An address looked at, a link that stays on its site, and a header with that link.
std::size_t link_header(std::string_view link, vtr::alloc::arena& memory, std::span<char> out) {
  constexpr std::string_view home = "https://shop.example/";
  if (const auto wrong = uri::find_mistake(link))
    return wrong->offset + *uri::describe(wrong->what);
  const auto kept = uri::resolve_same_origin(home, link, memory);
  const auto name = uri::encode(link, memory);
  fc::writer header(std::as_writable_bytes(out));
  header.integer(0, 4);
  header.string("location", {.lowercase = true});
  header.string(kept ? *kept : home);
  std::size_t at = 0;
  char room[16];
  const auto number = fc::read_integer<std::uint64_t>(header.written(), at, 4);
  const auto back = fc::read_text(header.written(), at, room);
  return header.needed() + (number ? 1 : 0) + (name ? name->size() : 0) + (back ? back->size() : 0);
}
} // namespace

extern "C" std::size_t vtr_data_probe(const char* text, std::size_t size, vtr::alloc::arena* memory,
                                      char* out);
extern "C" std::size_t vtr_data_probe(const char* text, std::size_t size, vtr::alloc::arena* memory,
                                      char* out) {
  return readings_kept({text, size}, *memory, {out, 256}) +
         link_header({text, size}, *memory, {out, 256});
}
