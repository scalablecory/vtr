// What a net::machine_name has in common wherever it runs: the class template's name, what a
// program is told of a name, and which names are allowed. On a system and in a test it is
// machine_name.hpp beside this; on a bare stack, net-config's machine_name.hpp.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/mdns/names.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/mdns/text_error.hpp>
#include <vtr/mdns/trouble.hpp>
#include <vtr/net/neighborhood.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net {

// In place of a network's type: the native stack of a machine without an operating system, which
// has one link and the port for itself.
struct bare_stack;

// A name under .local for this machine, with the services that it offers. A program writes
// `net::machine_name name(net, {.hostname = "coffee"}, page);` on every network, and names none of
// the parameters. `Services`: how many it can offer, 8 at most. `Pages`: where the messages'
// buffers come from.
template <std::size_t Services = 0, alloc::allocator Pages = alloc::pages,
          class Network = bare_stack>
class machine_name;

// What a machine_name on a network is made with.
struct name_options {
  // Without ".local": 1 to 50 letters, digits and hyphens, no hyphen at its ends. Copied.
  const char* hostname = nullptr;
  // The links to be found on: the physical ones, if nothing is said. What `only` points to is
  // read for as long as the name lives. A net::machine has one link, and does not look at this.
  link_choice links{};
};

// For how long a wait goes on that was given no limit, on a network.
inline constexpr time::duration name_limit = time::seconds(10), find_limit = time::seconds(3);

// An answer of now() and wait_for_change(). Two are equal when a program sees no difference.
struct name_state {
  char name[64]{}; // what the others see, without ".local"; empty while there is none
  mdns::trouble trouble = mdns::trouble::not_running;
  constexpr bool operator==(const name_state&) const noexcept = default;
};

// Refuses a host name or a service that nobody could ask for. Throws: `invalid_argument` with the
// mdns::text_error of what is wrong.
inline void check_host_and_services(const char* hostname, std::span<const mdns::service> list) {
  using enum mdns::text_error;
  if (!mdns::valid_hostname(hostname))
    vtr::raise<vtr::invalid_argument>(host_name);
  for (const mdns::service& s : list) {
    std::size_t size = 0;
    while (s.instance != nullptr && size < 64 && s.instance[size] != '\0' &&
           static_cast<unsigned char>(s.instance[size]) >= 0x20 && s.instance[size] != 0x7f)
      ++size;
    if (size == 0 || size > 63 || s.instance[size] != '\0')
      vtr::raise<vtr::invalid_argument>(service_name);
    if (s.type == nullptr || !mdns::valid_service_type(s.type))
      vtr::raise<vtr::invalid_argument>(service_type);
    if (!mdns::valid_txt(s.txt))
      vtr::raise<vtr::invalid_argument>(service_text);
  }
}

// Of the last message: why it did not go out, if it did not.
enum class unsent : std::uint8_t { no, no_buffer, refused };

// What stands in the way of the name. `conflicts`: whether another machine has claimed it
// since it was last ours.
[[nodiscard]] constexpr mdns::trouble judge_name(mdns::state now, bool conflicts,
                                                 unsent last) noexcept {
  if (last == unsent::no_buffer)
    return mdns::trouble::no_buffer;
  if (now == mdns::state::waiting_address)
    return mdns::trouble::no_address;
  if (last == unsent::refused)
    return mdns::trouble::not_sent;
  if (now != mdns::state::probing)
    return mdns::trouble::none;
  return conflicts ? mdns::trouble::taken : mdns::trouble::checking;
}

// The name `text`, "grinder.local". Throws: `invalid_argument` for what is no name under .local.
inline dns::name name_under_local(const char* text) {
  dns::name local, name, end;
  (void)local.assign("local");
  if (text != nullptr && name.assign(text) && name.size > local.size) {
    end.size = local.size;
    for (std::size_t i = 0; i < end.size; ++i)
      end.bytes[i] = name.bytes[name.size - end.size + i];
    if (equal(end, local))
      return name;
  }
  vtr::raise<vtr::invalid_argument>(vtr::errc::invalid_argument);
}

} // namespace vtr::net
