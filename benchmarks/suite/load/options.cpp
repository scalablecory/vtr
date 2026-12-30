#include "options.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <optional>
#include <system_error>
#include <utility>
#include <vtr/http/parser.hpp>
#include <vtr/uri/uri.hpp>

namespace load {
namespace {

using refusal = std::unexpected<std::string>;

std::string quoted(std::string_view text) { return "\"" + std::string(text) + "\""; }

template <class Number>
std::optional<Number> number(std::string_view text) {
  Number value{};
  const char* const last = text.data() + text.size();
  const auto read = std::from_chars(text.data(), last, value);
  if (text.empty() || read.ec != std::errc{} || read.ptr != last)
    return std::nullopt;
  return value;
}

std::expected<target, std::string> read_target(std::string_view typed) {
  std::string whole(typed);
  if (whole.find("://") == std::string::npos)
    whole = "http://" + whole;
  const auto parts = vtr::uri::parse(whole);
  if (!parts || !parts->has_authority)
    return refusal(quoted(typed) + " is no address of a web page. One is http://localhost:8080/");
  std::string scheme(parts->scheme);
  std::transform(scheme.begin(), scheme.end(), scheme.begin(),
                 [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
  if (scheme != "http" && scheme != "https")
    return refusal(quoted(typed) + " does not begin with http:// or https://");
  const auto at = vtr::uri::parse_authority(parts->authority);
  if (!at || at->host.empty())
    return refusal(quoted(typed) + " names no server");
  if (at->has_userinfo)
    return refusal("a name or password in the address is not sent: leave it out");
  target to;
  to.secure = scheme == "https";
  to.port = to.secure ? 443 : 80;
  to.host = at->host;
  if (to.host.front() == '[')
    to.host = to.host.substr(1, to.host.size() - 2);
  if (at->has_port && !at->port.empty()) {
    const auto port = at->port_number();
    if (!port || *port == 0)
      return refusal(quoted(at->port) + " is no port: they go from 1 to 65535");
    to.port = *port;
  }
  to.authority = parts->authority;
  to.path = parts->path.empty() ? "/" : std::string(parts->path);
  if (parts->has_query)
    to.path += "?" + std::string(parts->query);
  return to;
}

// A whole number from `least` to `most` for the option `name`.
template <class Number>
std::expected<Number, std::string> count(std::string_view name, std::string_view text, Number least,
                                         Number most) {
  const auto value = number<Number>(text);
  if (!value || *value < least || *value > most)
    return refusal(std::string(name) + " takes a whole number from " + std::to_string(least) +
                   " to " + std::to_string(most) + ", not " + quoted(text));
  return *value;
}

std::expected<double, std::string> read_rate(std::string_view text) {
  if (text.ends_with('%'))
    return refusal("--rate takes requests a second. For a share of the server's processors it is "
                   "--server-cpu " +
                   std::string(text));
  const auto value = number<double>(text);
  if (!value || !std::isfinite(*value) || *value < 1 || *value > 1e8)
    return refusal("--rate takes requests a second, from 1 to 100000000, not " + quoted(text));
  return *value;
}

// Whole numbers with commas between them, each from 1 to `most`; nothing when one is not.
template <class Number>
std::optional<std::vector<Number>> read_list(std::string_view text, Number most) {
  std::vector<Number> out;
  for (std::string_view left = text;;) {
    const std::size_t comma = left.find(',');
    std::string_view one = left.substr(0, comma);
    if (one.ends_with('%'))
      one.remove_suffix(1);
    const auto value = number<Number>(one);
    if (!value || *value < 1 || *value > most)
      return std::nullopt;
    out.push_back(*value);
    if (comma == std::string_view::npos)
      return out;
    left.remove_prefix(comma + 1);
  }
}

// "50", "50%" or "25,50,75".
std::expected<std::vector<std::uint32_t>, std::string> read_shares(std::string_view text) {
  if (auto out = read_list<std::uint32_t>(text, 95))
    return *std::move(out);
  return refusal("--server-cpu takes percents from 1 to 95, as in 50 or 25,50,75, not " +
                 quoted(text));
}

std::expected<std::vector<int>, std::string> read_processes(std::string_view text) {
  if (auto out = read_list<int>(text, 1 << 30); out && !text.contains('%'))
    return *std::move(out);
  return refusal("--server-pid takes the numbers of processes, as in 4711 or 4711,4712, not " +
                 quoted(text));
}

// "Authorization: Bearer abc". A refusal does not repeat the value, which may be a secret.
std::expected<header, std::string> read_header(std::string_view text) {
  const std::size_t colon = text.find(':');
  if (colon == std::string_view::npos || colon == 0)
    return refusal("--header takes a name, a colon and a value in one pair of quotes, as in "
                   "--header \"Authorization: Bearer abc\"");
  const std::string_view name = text.substr(0, colon);
  std::string_view value = text.substr(colon + 1);
  const auto blank = [](char c) { return c == ' ' || c == '\t'; };
  while (!value.empty() && blank(value.front()))
    value.remove_prefix(1);
  while (!value.empty() && blank(value.back()))
    value.remove_suffix(1);
  if (!std::all_of(name.begin(), name.end(), vtr::http::is_tchar))
    return refusal(quoted(name) + " is no name of a header");
  if (value.empty())
    return refusal("--header " + quoted(name) +
                   " has no value. The whole goes in one pair of quotes, as in --header \"" +
                   std::string(name) + ": abc\"");
  if (std::any_of(value.begin(), value.end(), [](char c) {
        return (static_cast<unsigned char>(c) < ' ' && c != '\t') || c == '\x7f';
      }))
    return refusal("the value of --header " + quoted(name) + " has a line break or the like in it");
  if (vtr::http::iequal(name, "host"))
    return refusal("--header has no Host: it is that of the address");
  // They say where a request ends, or what becomes of its connection.
  constexpr std::string_view own[] = {
      "connection", "content-length",   "expect", "http2-settings",
      "keep-alive", "proxy-connection", "te",     "transfer-encoding",
      "trailer",    "upgrade"};
  for (const std::string_view one : own)
    if (vtr::http::iequal(name, one))
      return refusal(quoted(name) + " is this program's own to say, not for --header");
  return header{std::string(name), std::string(value)};
}

std::string all_scenarios() {
  std::string out;
  for (const scenario_line& each : scenarios())
    out += (out.empty() ? "" : ", ") + std::string(each.name);
  return out;
}

// Whether what stands beside the scenario fits it; else the line that says why not.
std::string unfit_scenario(const options& what, bool counted) {
  if (what.mix.name.empty())
    return counted ? "--count belongs to a --scenario" : "";
  const scenario_line* const line = find_scenario(what.mix.name);
  if (line == nullptr)
    return "there is no scenario " + quoted(what.mix.name) + ". There are " + all_scenarios();
  if (counted && line->usual_count == 0)
    return "--count is for queries, updates and cached-queries: " + what.mix.name +
           " has no number of rows";
  if (what.to.path != "/")
    return "a --scenario has pages of its own: give the server's address alone, without " +
           quoted(what.to.path);
  for (const header& each : what.to.headers)
    if (vtr::http::iequal(each.name, "content-type") ||
        (line->shop && vtr::http::iequal(each.name, "authorization")))
      return "the scenario " + what.mix.name + " sends its own " + each.name +
             ": leave that --header out";
  return "";
}

} // namespace

std::expected<options, std::string> read_options(std::span<const char* const> words) {
  options out;
  bool has_target = false;
  bool counted = false;        // --count was there
  std::vector<header> headers; // of the target, which may come behind them
  std::string refused;
  // Puts the value of `read` in its place, or notes why there is none.
  const auto keep = [&refused](auto& place, auto read) {
    if (read)
      place = std::move(*read);
    else
      refused = read.error();
  };
  for (std::size_t i = 0; i < words.size() && refused.empty(); ++i) {
    std::string_view name = words[i];
    if (name == "--help" || name == "-h") {
      out.help = true;
      return out;
    }
    if (name == "--elsewhere") {
      out.elsewhere = true;
      continue;
    }
    if (name == "--h3-to-machine") {
      out.h3_to_machine = true;
      continue;
    }
    if (name == "--built-elsewhere") {
      out.built_elsewhere = true;
      continue;
    }
    if (name == "--http2" || name == "--http3") {
      const protocol asked = name == "--http2" ? protocol::http2 : protocol::http3;
      if (out.speaks != protocol::http1 && out.speaks != asked)
        return refusal("one protocol at a time: --http2 or --http3");
      out.speaks = asked;
      continue;
    }
    if (name == "--h2c")
      return refusal("h2c is HTTP/2 without TLS: --http2 with an http:// address");
    if (name == "--h3c")
      return refusal("there is no HTTP/3 without TLS: QUIC, on which it runs, has TLS built in, "
                     "and no standard leaves it out");
    if (!name.starts_with("--")) {
      if (has_target)
        return refusal("one address at a time: " + quoted(name) + " is a second");
      has_target = true;
      keep(out.to, read_target(name));
      continue;
    }
    constexpr std::string_view known[] = {
        "--connections", "--at-once",        "--rate",   "--server-cpu", "--server-processors",
        "--server-pid",  "--seconds",        "--runs",   "--warm-up",    "--threads",
        "--trust",       "--addresses",      "--header", "--scenario",   "--count",
        "--result",      "--seconds-at-most"};
    std::string_view value;
    const std::size_t equals = name.find('=');
    if (equals != std::string_view::npos) {
      value = name.substr(equals + 1);
      name = name.substr(0, equals);
    }
    if (std::find(std::begin(known), std::end(known), name) == std::end(known))
      return refusal("there is no " + std::string(name) + ". --help says what there is");
    if (equals == std::string_view::npos) {
      if (i + 1 == words.size())
        return refusal(std::string(name) +
                       (name == "--trust"      ? " needs a file or a fingerprint after it"
                        : name == "--result"   ? " needs a file after it"
                        : name == "--header"   ? " needs a name, a colon and a value after it"
                        : name == "--scenario" ? " needs a name after it, one of " + all_scenarios()
                                               : std::string(" needs a number after it")));
      value = words[++i];
    }
    if (name == "--trust")
      out.trust = value;
    else if (name == "--result") {
      if (value.empty())
        return refusal("--result needs a file after it");
      out.result = value;
    } else if (name == "--header")
      keep(headers.emplace_back(), read_header(value));
    else if (name == "--scenario") {
      if (value.empty())
        return refusal("--scenario needs a name after it, one of " + all_scenarios());
      out.mix.name = value;
    } else if (name == "--count") {
      counted = true;
      keep(out.mix.count, count<std::uint32_t>(name, value, 1, 500));
    } else if (name == "--connections")
      keep(out.connections, count<std::size_t>(name, value, 1, 1'000'000));
    else if (name == "--addresses")
      keep(out.addresses, count<std::size_t>(name, value, 1, 250));
    else if (name == "--at-once")
      keep(out.at_once, count<std::size_t>(name, value, 1, 10'000));
    else if (name == "--rate")
      keep(out.rate, read_rate(value));
    else if (name == "--server-cpu")
      keep(out.server_cpu, read_shares(value));
    else if (name == "--server-pid")
      keep(out.server_pid, read_processes(value));
    else if (name == "--server-processors")
      keep(out.server_processors, count<std::size_t>(name, value, 1, 4'096));
    else if (name == "--seconds")
      keep(out.seconds, count<std::uint32_t>(name, value, 1, 86'400));
    else if (name == "--seconds-at-most")
      keep(out.seconds_at_most, count<std::uint32_t>(name, value, 1, 86'400));
    else if (name == "--warm-up")
      keep(out.warm_up, count<std::uint32_t>(name, value, 0, 3'600));
    else if (name == "--runs")
      keep(out.runs, count<std::uint32_t>(name, value, 1, 1'000));
    else
      keep(out.threads, count<std::size_t>(name, value, 1, 1'024));
  }
  if (!refused.empty())
    return refusal(refused);
  if (!has_target)
    return refusal("which server? Give its address, as in: load http://localhost:8080/");
  out.to.headers = std::move(headers);
  if (std::string why = unfit_scenario(out, counted); !why.empty())
    return refusal(std::move(why));
  if (!out.trust.empty() && !out.to.secure)
    return refusal("--trust is for an https:// address: there is no certificate with http://");
  if (out.speaks == protocol::http3 && !out.to.secure)
    return refusal(
        "--http3 is for an https:// address: QUIC, on which HTTP/3 runs, has TLS always");
  if (out.h3_to_machine && out.speaks != protocol::http3)
    return refusal("--h3-to-machine is for --http3");
  if (out.rate > 0 && !out.server_cpu.empty())
    return refusal("--server-cpu finds the rate itself: leave --rate out, or --server-cpu");
  if (out.seconds_at_most != 0 && out.server_cpu.empty())
    return refusal("--seconds-at-most is for --server-cpu, whose looks say how long a run has to "
                   "be. Without it, --seconds says it");
  if (out.seconds_at_most != 0 && out.seconds_at_most < out.seconds)
    return refusal("--seconds-at-most is less than --seconds, " + std::to_string(out.seconds));
  if (out.speaks != protocol::http1 && out.at_once > most_streams)
    return refusal("with " + std::string(name_of(out.speaks)) + " at most " +
                   std::to_string(most_streams) +
                   " requests are at once on a connection, for every server alike: ASP.NET Core "
                   "takes no more. Give more --connections");
  return out;
}

std::size_t threads_for(const options& what, std::size_t processors) noexcept {
  const std::size_t wanted =
      what.threads != 0 ? what.threads : std::max<std::size_t>(1, processors / 4);
  return std::min(wanted, what.connections);
}

std::string help_text() {
  std::string names;
  for (const scenario_line& each : scenarios())
    names += "  " + std::string(each.name) + std::string(16 - each.name.size(), ' ') +
             std::string(each.what) + "\n";
  return "load ADDRESS [options]: how many requests a second a web server answers, and how long "
         "they take\n"
         "\n"
         "  --connections N  connections to the server (64)\n"
         "  --addresses N    for tens of thousands of them: N addresses, from 127.0.0.1 on, on\n"
         "                   each of which the server listens (1)\n"
         "  --http2          the requests go by HTTP/2; with http:// that is h2c, which the "
         "server\n"
         "                   has to expect there. Without it they go by HTTP/1.1\n"
         "  --http3          the requests go by HTTP/3, for an https:// address\n"
         "  --at-once N      requests under way on each connection (1); HTTP/1.1 answers them\n"
         "                   one after another, HTTP/2 and HTTP/3 each as soon as it can\n"
         "  --rate N         requests a second. Without it the server gets the next request as\n"
         "                   soon as it has answered one: as much as it can do\n"
         "  --server-cpu N   finds the rate at which the server uses N percent of its processors,\n"
         "                   and measures there; 25,50,75 does it for each\n"
         "  --server-processors N\n"
         "                   how many processors those are, when the server was given fewer than\n"
         "                   it may run on\n"
         "  --server-pid N   the process of the server, or several as in 4711,4712, when others\n"
         "                   do the work than those that listen and their children\n"
         "  --seconds N      how long each run is measured (10)\n"
         "  --seconds-at-most N\n"
         "                   with --server-cpu: a server whose share moves by itself gets more\n"
         "                   looks, and longer runs, up to N seconds\n"
         "  --warm-up N      seconds of the same load before the first run, not measured (15), "
         "and\n"
         "                   up to four times as many while the last ones still differ from those\n"
         "                   before them; .NET on one busy processor needs 100 or more\n"
         "  --runs N         runs, whose median is told, and the lowest and highest (3)\n"
         "  --threads N      threads that make the load (a quarter of the processors)\n"
         "  --header \"NAME: VALUE\"\n"
         "                   goes with each request, as \"Authorization: Bearer abc\" for a page\n"
         "                   behind a sign-in; may be given several times\n"
         "  --trust FILE     for https: the server's own certificate, or that of the authority\n"
         "                   that signed it, as a .pem file; or the certificate's SHA-256\n"
         "                   fingerprint. Without it, the authorities that this system trusts\n"
         "  --result FILE    keeps all of it in a new file, for benchmarks/suite/compare.py\n"
         "  --elsewhere      the server is on another computer, and you may load it\n"
         "  --h3-to-machine  with --http3 on Windows: the server is a machine of Hyper-V here.\n"
         "                   Windows may ask about its firewall\n"
         "  --built-elsewhere\n"
         "                   a server of the benchmark suite is measured though it was built from\n"
         "                   other sources than those that are there now, or nobody knows from "
         "which\n"
         "  --scenario NAME  asks a server of the benchmark suite for what the scenario has,\n"
         "                   instead of one page: a name of the list below\n"
         "  --count N        rows that a request of queries, updates or cached-queries wants\n"
         "\n"
         "Scenarios, those of the shop with the databases that benchmarks/suite/database.py "
         "starts:\n" +
         names +
         "\n"
         "  load http://localhost:8080/\n"
         "  load https://localhost:8443/ --trust server.pem\n"
         "  load https://localhost:8443/ --trust server.pem --http2 --at-once 10\n"
         "  load http://localhost:8080/ --rate 10000\n"
         "  load http://localhost:8080/ --server-cpu 25,50,75\n"
         "  load http://localhost:8080/ --scenario browse\n";
}

} // namespace load
