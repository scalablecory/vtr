// Where a server keeps what makes it the same one after a restart: its key (vtr/web/https.hpp)
// and its password (vtr/web/password.hpp), each in a place of its own.
//
// - web::kept_in("house.key"): in a file, which only the person who runs the program can read. It
//   is made at the first start, and replaced whole, so that a power cut leaves the old one or the
//   new one. Where others can read or change it, the server says so and goes on. Servers
//   that start at the same time, in threads or programs, make it one at a time, and all serve
//   what is in it. They ask for its lock for 2 s at most, and go on without it: then, or where
//   files have no locks, one can serve what another has replaced in the file. A link by that name
//   is followed when the file is read, and gives way to a file when it is replaced.
// - web::kept_in(place): in a place that keeps one value of the kind that the option names, as
//   kept::value has them in flash or on a disk (vtr/kept/value.hpp). It outlives the server.
// A place that holds something else, or what is damaged, ends serve before it serves, and
// nothing is written over.
#pragma once

#include <concepts>
#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/web/detail/own_text.hpp>

namespace vtr::web {

// A place that keeps one `Value`, as kept::kept_value<Value, ...> is.
template <class Place, class Value>
concept place_for = requires(Place& place, Value value) {
  { place.load() } -> std::same_as<task<std::optional<Value>>>;
  { place.save(value) } -> std::same_as<task<void>>;
};

// Made anew at each start, a file, or a place of kept::value.
struct kept_nowhere {};
// kept_in(path) makes it.
struct kept_in_file {
  detail::own_text path;
};
// The place outlives the server.
template <class Place>
struct kept_in_place {
  Place* place;
};

// The file is for one server, and for one thing of it. The path is copied, into a block of the
// default pool that the server keeps to its end. Throws: out_of_space.
inline kept_in_file kept_in(std::string_view path) { return {detail::own_text(path)}; }
template <class Place>
  requires requires(Place& place) { place.load(); }
constexpr kept_in_place<Place> kept_in(Place& place) noexcept {
  return {&place};
}

namespace detail {

// What an option can be told: nowhere, a file, or a place for its kind of value.
template <class Kept, class Value>
inline constexpr bool can_keep =
    std::same_as<Kept, kept_nowhere> || std::same_as<Kept, kept_in_file>;
template <class Place, class Value>
inline constexpr bool can_keep<kept_in_place<Place>, Value> = place_for<Place, Value>;

// A network whose system keeps a file that only its user can read, as net::system_network does.
template <class Network>
concept keeps_secrets = requires(Network& net, std::string_view path, std::span<std::byte> out,
                                 std::span<const std::byte> bytes) {
  { net.read_secret(path, out)->size } -> std::convertible_to<std::size_t>;
  { net.read_secret(path, out)->others_can_read } -> std::convertible_to<bool>;
  { net.read_secret(path, out)->others_can_write } -> std::convertible_to<bool>;
  { net.read_secret(path, out)->mend } -> std::convertible_to<std::string_view>;
  net.write_secret(path, bytes);
  { net.lock_secret(path).has_value() } -> std::convertible_to<bool>;
};

} // namespace detail
} // namespace vtr::web
