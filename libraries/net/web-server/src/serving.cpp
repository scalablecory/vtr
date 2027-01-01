// What a server knows of its connections, which requests it refuses, and its lines for people.
#include <vtr/web/detail/serving.hpp>

#include <algorithm>
#include <cstring>
#include <vtr/charconv/integer.hpp>
#include <vtr/io/address.hpp>
#include <vtr/web/detail/called.hpp>

namespace vtr::web::detail {

namespace {

constexpr refusal for_another_name{
    421, "This server is for the machine that it runs on, and answers to localhost and to\n"
         "addresses. The name in this request only points here. Its program can allow the name,\n"
         "with web::called.\n"};
constexpr refusal from_another_site{
    403, "A page of another website sent this request, and only this server's own pages may\n"
         "change something here. Its program can allow that website's name, with web::called.\n"};
constexpr refusal too_many{503, too_many_requests};

// The host of a Host field, without its port and a dot at its end.
std::string_view host_of(std::string_view field) noexcept {
  if (field.starts_with('['))
    return field.substr(0, field.find(']') + 1);
  field = field.substr(0, field.find(':'));
  if (field.ends_with('.'))
    field.remove_suffix(1);
  return field;
}

// Digits and dots alone, or in brackets: an address, for no name in the DNS ends in a number
// (RFC 3696 2). Also no text at all, from a client that names no host: no browser is one.
bool is_address(std::string_view host) noexcept {
  return host.starts_with('[') ||
         std::ranges::all_of(host, [](char c) { return c == '.' || (c >= '0' && c <= '9'); });
}

bool is_called(std::string_view host, const serving& all) noexcept {
  return all.is_among != nullptr && all.is_among(all.names, host);
}
// Whether a page of this origin may change something here. `asked` is the request's Host field.
// For this machine alone: its own pages, at whatever port. An address says so only if it is a
// loopback one: others have pages too. For everybody: the pages that came from here, under the
// name or address and the port that this request has too. Another port of this host can be
// another's website; a browser leaves out the usual port of a scheme in both fields.
bool allows_origin(std::string_view origin, std::string_view asked, const serving& all) noexcept {
  const std::size_t scheme = origin.find("://");
  if (scheme == std::string_view::npos)
    return false; // "null": a page that hides where it comes from
  const std::string_view place = origin.substr(scheme + 3);
  const std::string_view host = host_of(place);
  if (is_called(host, all))
    return true;
  if (all.for_everybody)
    return !host.empty() && same_name(place, asked);
  return same_name(host, "localhost") || host == "[::1]" ||
         (host.starts_with("127.") && is_address(host));
}

// The size of the buffers that requests are read into. Throws: bad_limits, bad_times.
std::uint32_t looked_at(const web::limits& most, const web::times& waits) {
  if (!most.valid())
    raise<invalid_argument>(serve_error::bad_limits);
  if (!waits.valid())
    raise<invalid_argument>(serve_error::bad_times);
  return std::max(most.receive_bytes, most.header_bytes);
}

} // namespace

serving::serving(const web::limits& most, const web::times& waits, alloc::arena_memory* given)
    : requests(looked_at(most, waits)), answers(4096),
      arenas(given != nullptr ? given : &own_arenas), most_connections(most.connections),
      most_requests(most.requests), last_answers(waits.last_answers), quiet(waits.quiet) {
  config.limits.max_head = most.header_bytes;
  config.limits.max_body = most.body_bytes;
  static_assert(web::no_limit == http::no_limit);
  config.max_requests_per_connection = most.requests_until_close;
  config.idle_timeout = waits.silence;
  config.head_timeout = waits.head;
  config.body_timeout = waits.body;
  config.write_timeout = waits.sending;
  config.cut = cut.token();
}

visit::visit(serving& of) noexcept : asking(of), hard(of.cut.token()) {
  ++all->connections;
  all->ending.token().register_callback(*this, &ends);
}
visit::~visit() {
  answered();
  if (--all->connections == 0 && all->ending.requested())
    all->gone.request_cancel();
}
void visit::streams() noexcept {
  asking::streams();
  if (all->ending.requested())
    hard.source().request_cancel();
}

const refusal* asking::refuses(const http::request_head& head) const noexcept {
  // A page of any website can have its own name point to this machine, and then reads what is
  // served here as its own (DNS rebinding). It cannot do so with an address or `localhost`. One
  // for everybody can tell such a name from its own only when it has one, by web::found_as.
  const std::string_view host = host_of(head.host);
  if (!is_address(host) && !same_name(host, "localhost") && !is_called(host, *all)) {
    if (!all->for_everybody)
      return &for_another_name;
    const refusal* const no =
        all->hosts != nullptr ? all->hosts->refuses(*all->hosts, host) : nullptr;
    if (no != nullptr)
      return no;
  }
  // Such a page may also send a request here without seeing the answer. A browser names the
  // page's origin then (RFC 6454 7), but for a GET.
  const std::string_view origin = head.find("Origin");
  if (!origin.empty() && head.method != "GET" && head.method != "HEAD" &&
      !allows_origin(origin, head.host, *all))
    return &from_another_site;
  return all->running < all->most_requests ? nullptr : &too_many;
}
const refusal* asking::admit(const http::request_head& head) noexcept {
  const refusal* const no = refuses(head);
  if (no == nullptr) {
    begins(); // it may have come whole with the one before, and then nothing was read for it
    ++all->running;
    counted_ = true;
  }
  return no;
}
void asking::streams() noexcept {
  streams_ = true;
  ++all->streaming;
}
void asking::begins() noexcept {
  all->begun += asked ? 0 : 1;
  asked = true;
}
void asking::answered() noexcept {
  all->begun -= asked ? 1 : 0;
  if (streams_)
    --all->streaming;
  if (counted_)
    --all->running;
  counted_ = false;
  streams_ = false;
  asked = false;
}
void visit::answered() noexcept {
  asking::answered();
  // `cut_idle` stays as it is: a request was under way, so http still reads away what its client
  // sends behind the answer.
  if (reading != nullptr && all->ending.requested())
    reading->request_cancel();
}
void visit::ends(io::cancel_registration* self) noexcept {
  auto* const one = static_cast<visit*>(self);
  if (one->streams_)
    one->hard.source().request_cancel();
}

line& line::operator<<(std::string_view text) noexcept {
  const std::size_t fits = std::min(text.size(), sizeof text_ - size_);
  // One line stays one, and moves no cursor, also when what was thrown repeats a client's words.
  for (const char c : text.substr(0, fits)) {
    const auto byte = static_cast<unsigned char>(c);
    // U+0080 to U+009F, which some terminals obey as they do ESC and a letter.
    const bool second_control =
        size_ != 0 && text_[size_ - 1] == '\xc2' && byte >= 0x80 && byte < 0xa0;
    if (second_control)
      text_[size_ - 1] = ' ';
    text_[size_++] = byte < 0x20 || byte == 0x7f || second_control ? ' ' : c;
  }
  return *this;
}
line& line::operator<<(std::uint64_t number) noexcept {
  char digits[charconv::max_integer_chars<std::uint64_t>];
  return *this << std::string_view(digits, charconv::format_integer(number, digits));
}

void add_address(line& out, const place_served& at, const io::ipv6_address& host) noexcept {
  const io::ipv6_endpoint whole(host, at.port);
  out << at.scheme << "://";
  if (whole.is_v4())
    out << io::text(whole.v4()).c_str();
  else
    out << io::text(whole).c_str();
  out << at.page;
}
line serving_line(const place_served& at, const io::ipv6_address& host, bool for_others_too,
                  std::optional<io::ipv6_address> own) noexcept {
  line out;
  out << "serving on ";
  add_address(out, at, host);
  if (for_others_too)
    out << " and for other machines";
  if (for_others_too && own) {
    out << " at ";
    add_address(out, at, *own);
  }
  return out;
}
line failure_line(std::string_view method, std::string_view target, const std::exception* thrown,
                  unsigned untold) noexcept {
  const std::string_view path = target.substr(0, target.find('?'));
  line out;
  out << method << " " << path.substr(0, most_of_a_path)
      << (path.size() > most_of_a_path ? "..." : "") << " failed";
  if (untold != 0)
    out << " (and " << std::uint64_t{untold} << " more before)";
  out << ": "
      << (thrown != nullptr ? std::string_view(thrown->what())
                            : std::string_view("it threw what is no std::exception"));
  return out;
}
line ending_line(unsigned running, unsigned arriving, bool by_key) noexcept {
  line out;
  out << "ending: ";
  if (running != 0)
    out << std::uint64_t{running}
        << (running == 1 ? " request still gets its answer" : " requests still get their answer");
  if (arriving != 0)
    out << (running != 0 ? ", and " : "") << std::uint64_t{arriving}
        << (running != 0    ? ""
            : arriving == 1 ? " request"
                            : " requests")
        << (arriving == 1 ? " is still being sent" : " are still being sent");
  if (by_key)
    out << " (Ctrl-C again ends at once)";
  return out;
}
line waiting_line(unsigned running) noexcept {
  line out;
  out << "still waiting: " << std::uint64_t{running}
      << (running == 1 ? " handler goes on after its request was stopped"
                       : " handlers go on after their requests were stopped");
  return out;
}

line full_line(unsigned open, std::string_view reason) noexcept {
  line out;
  out << "no more connections get in for now, with " << std::uint64_t{open} << " open: " << reason;
  return out;
}

std::optional<serve_error> why_no_listener(const failure& below, std::uint16_t port) noexcept {
  if (below.code() == errc::address_in_use)
    return serve_error::port_taken;
  // The systems' word for "not allowed" has no code of its own.
  if (below.code() == errc::io_failure && port != 0 && port < 1024)
    return serve_error::port_refused;
  return {};
}
line no_port_line(serve_error why, std::uint16_t port) noexcept {
  line out;
  out << "port " << std::uint64_t{port}
      << (why == serve_error::port_taken
              ? " is in use: by another program, or this one runs already"
              : " is not for this program");
  return out;
}
line no_address_line(const io::ipv6_address& host) noexcept {
  line out;
  if (host.is_v4_mapped())
    out << io::text(host.v4()).c_str();
  else
    out << io::text(host).c_str();
  out << " is no address of this machine";
  return out;
}

} // namespace vtr::web::detail
