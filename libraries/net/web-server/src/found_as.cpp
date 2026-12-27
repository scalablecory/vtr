// The name of web::found_as, and the server's lines about it.
#include <vtr/web/found_as.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <vtr/web/detail/called.hpp>

namespace vtr::web {

namespace {

constexpr std::string_view local = ".local";

bool ends_in(std::string_view name, std::string_view end) noexcept {
  return name.size() > end.size() && detail::same_name(name.substr(name.size() - end.size()), end);
}

// "lamp.local" for "lamp", and for "lamp.local".
detail::own_text with_local(std::string_view name) {
  if (ends_in(name, local))
    name.remove_suffix(local.size());
  // One that is too long stays that, and net::machine_name refuses it.
  std::array<char, mdns::max_hostname + 1 + local.size()> text;
  const std::size_t size = std::min(name.size(), text.size() - local.size());
  std::copy_n(name.data(), size, text.data());
  std::copy_n(local.data(), local.size(), text.data() + size);
  return detail::own_text({text.data(), size + local.size()});
}

// "http://lamp.local:8080/porch"
void add_name(detail::line& out, const detail::place_served& at, std::string_view name) noexcept {
  out << at.scheme << "://" << name << local;
  if (at.port != (at.scheme == "https" ? 443 : 80))
    out << ":" << std::uint64_t{at.port};
  out << at.page;
}

} // namespace

found_as::found_as(std::string_view name, net::link_choice where)
    : text(with_local(name)), links(where) {}

namespace detail {

// The names that no website can have: under .local (RFC 6762 3), .home.arpa (RFC 8375) and
// .internal (ICANN, 2024), .lan, which OpenWrt's routers use and the root zone has not, and those
// of one label, which routers and Windows know in a network. Not .box, where anybody can have a
// name.
const refusal* foreign_names::look_at(host_check& self, std::string_view host) noexcept {
  if (!host.contains('.') || ends_in(host, local) || ends_in(host, ".home.arpa") ||
      ends_in(host, ".internal") || ends_in(host, ".lan"))
    return nullptr;
  auto& its = static_cast<foreign_names&>(self);
  const time::instant now = its.loop_->now();
  if (now >= its.quiet_until_) {
    its.quiet_until_ = now + between_lines;
    line out;
    // A name has at most 253 characters, and a client may send more.
    out << "refused " << host.substr(0, 100)
        << ": a website could point its name here. If it is this server's, the program allows it "
           "with web::called";
    if (host.size() <= 40)
      out << "{\"" << host << "\"}";
    its.tell(its.server, out.view());
  }
  return &its.no_;
}

foreign_names::foreign_names(exec::executor& loop) noexcept
    : host_check{&look_at}, loop_(&loop), no_{421, {}, "text/html; charset=utf-8"} {
  lead_to({}, {}, {});
}

void foreign_names::lead_to(const place_served& at, std::string_view name,
                            const std::optional<io::ipv6_address>& host) noexcept {
  place_served front = at;
  front.page = "/"; // the program's own path may be a long one, and this leads there
  line link;
  if (!name.empty())
    add_name(link, front, name);
  else if (host)
    add_address(link, front, *host);
  page_ = {};
  // Twice the longest link and these words fit into a line.
  page_ << "<p>This name is not known here. ";
  if (link.view().empty())
    page_ << "Open the machine by its address, or by a name that only a network at home has: one "
             "without a dot, or under .local, .lan, .home.arpa or .internal.</p>";
  else
    page_ << "Open <a href=\"" << link.view() << "\">" << link.view() << "</a></p>";
  no_.text = page_.view();
}

local_names::local_names(std::string_view whole) noexcept {
  all[0] = whole;
  const std::size_t own = whole.size() - local.size();
  for (std::size_t i = 0; i < count - 1; ++i) {
    char* const text = texts_[i];
    std::ranges::copy(whole.substr(0, own), text);
    text[own] = '-';
    text[own + 1] = static_cast<char>('2' + i);
    std::ranges::copy(local, text + own + 2);
    all[i + 1] = {text, whole.size() + 2};
  }
}

line name_line(const place_served& at, std::string_view whole, std::string_view name) noexcept {
  const std::string_view asked = whole.substr(0, whole.size() - local.size());
  const bool secret = at.scheme == "https";
  line out;
  out << "serving on ";
  add_name(out, at, name);
  if (!same_name(name, asked)) {
    // It is the asked one, a hyphen and a number from 2.
    static_assert(last_certified_number == 9);
    const bool certified = name.size() == asked.size() + 2;
    out << " (another machine is called " << asked
        << (secret && !certified ? "; browsers warn of its certificate)" : ")");
  }
  return out;
}

line no_name_line(const place_served& at, std::string_view whole, mdns::trouble why,
                  const std::optional<io::ipv6_address>& host) noexcept {
  if (why != mdns::trouble::no_address)
    return no_name_line(at, whole, mdns::describe(why), host);
  line out;
  out << whole << " waits for a network";
  return out;
}

line no_name_line(const place_served& at, std::string_view whole, const char* why,
                  const std::optional<io::ipv6_address>& host) noexcept {
  line out;
  out << "no name " << whole << ": " << why;
  if (host) {
    out << ". Open ";
    add_address(out, at, *host);
  }
  return out;
}

} // namespace detail
} // namespace vtr::web
