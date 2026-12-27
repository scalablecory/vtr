// The name of web::found_as, and the server's lines about it.
#include <vtr/web/found_as.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <vtr/web/detail/called.hpp>

namespace vtr::web {

namespace {

constexpr std::string_view local = ".local";

// "lamp.local" for "lamp", and for "lamp.local".
detail::own_text with_local(std::string_view name) {
  if (name.size() > local.size() &&
      detail::same_name(name.substr(name.size() - local.size()), local))
    name.remove_suffix(local.size());
  // One that is too long stays that, and net::machine_name refuses it.
  std::array<char, mdns::max_hostname + 1 + local.size()> text;
  const std::size_t size = std::min(name.size(), text.size() - local.size());
  std::copy_n(name.data(), size, text.data());
  std::copy_n(local.data(), local.size(), text.data() + size);
  return detail::own_text({text.data(), size + local.size()});
}

} // namespace

found_as::found_as(std::string_view name, net::link_choice where)
    : text(with_local(name)), links(where) {}

namespace detail {

line name_line(std::string_view scheme, std::string_view whole, std::string_view name,
               std::uint16_t port) noexcept {
  const std::string_view asked = whole.substr(0, whole.size() - local.size());
  line out;
  out << "serving on " << scheme << "://" << name << local;
  if (port != (scheme == "https" ? 443 : 80))
    out << ":" << std::uint64_t{port};
  out << "/";
  if (!same_name(name, asked))
    out << " (another machine is called " << asked
        << (scheme == "https" ? ", and the certificate is for that name: browsers warn)" : ")");
  return out;
}

line no_name_line(std::string_view scheme, std::string_view whole, mdns::trouble why,
                  const std::optional<io::ipv6_endpoint>& at) noexcept {
  if (why != mdns::trouble::no_address)
    return no_name_line(scheme, whole, mdns::describe(why), at);
  line out;
  out << whole << " waits for a network";
  return out;
}

line no_name_line(std::string_view scheme, std::string_view whole, const char* why,
                  const std::optional<io::ipv6_endpoint>& at) noexcept {
  line out;
  out << "no name " << whole << ": " << why;
  if (at)
    out << ". Open " << scheme << "://"
        << (at->is_v4() ? io::text(at->v4()).c_str() : io::text(*at).c_str()) << "/";
  return out;
}

} // namespace detail
} // namespace vtr::web
