#include <vtr/sim/trial.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <variant>
#include <vtr/core/panic.hpp>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/ip/icmp6.hpp>
#include <vtr/ip/ipv4.hpp>
#include <vtr/ip/ipv6.hpp>
#include <vtr/sim/search.hpp>
#include <vtr/tcp/packet.hpp>
#include <vtr/udp/packet.hpp>

namespace vtr::sim {
namespace detail {
namespace {

// Lines kept of each sort, the latest: enough for a screen, and little to hold in a search.
constexpr std::size_t kept_lines = 20;
// The first bytes of a payload that a line can show.
constexpr std::size_t shown_bytes = 48;

std::string seconds_text(vtr::time::duration d) {
  char text[32];
  std::snprintf(text, sizeof text, "%.3f s", static_cast<double>(d.ns) / 1e9);
  return text;
}
double seconds_of(vtr::time::instant t) { return static_cast<double>(t.ns) / 1e9; }

// The start of a payload.
struct excerpt {
  std::size_t size = 0; // of the whole
  std::array<std::byte, shown_bytes> bytes{};

  excerpt() = default;
  explicit excerpt(std::span<const std::byte> all) : size(all.size()) {
    std::copy_n(all.begin(), std::min(size, bytes.size()), bytes.begin());
  }
  [[nodiscard]] std::span<const std::byte> view() const {
    return std::span(bytes).first(std::min(size, bytes.size()));
  }
};

// The first line of a text in quotes, or nothing when the bytes are no text or are all the
// same.
std::string quoted(const excerpt& e) {
  std::string line;
  for (const std::byte b : e.view()) {
    const auto c = std::to_integer<char>(b);
    if (c == '\r' || c == '\n')
      break;
    if (c < ' ' || c > '~')
      return {};
    line += c;
  }
  if (line.empty() || (line.size() > 1 && line.find_first_not_of(line[0]) == std::string::npos))
    return {};
  return '"' + line + (line.size() < e.size ? "...\"" : "\"");
}
std::string bytes_words(const excerpt& e) {
  if (e.size == 0)
    return "nothing in it";
  if (std::string text = quoted(e); !text.empty())
    return text;
  std::string text = std::to_string(e.size) + (e.size == 1 ? " byte:" : " bytes:");
  constexpr std::size_t most = 12;
  for (const std::byte b : e.view().first(std::min(e.view().size(), most))) {
    char digits[4];
    std::snprintf(digits, sizeof digits, " %02x", std::to_integer<unsigned>(b));
    text += digits;
  }
  return text + (e.size > most ? " ..." : "");
}

// A TCP segment with its numbers counted from the connection's start.
struct tcp_line {
  std::string from, to;
  std::int64_t first = 0, acknowledged = 0;
  std::uint32_t window = 0;  // in bytes
  bool window_scaled = true; // else it may count more than bytes: its SYN was not heard
  std::uint8_t flags = 0;
  bool again = false;    // some of it was sent before
  std::string further{}; // " and A to B" for each range that it has beside those (SACK)
  excerpt data{};

  [[nodiscard]] std::string words() const {
    std::string text = "TCP " + from + " -> " + to;
    if (flags & tcp::flag::syn)
      text += "  SYN";
    if (data.size != 0) {
      text += "  bytes " + std::to_string(first) + " to " +
              std::to_string(first + static_cast<std::int64_t>(data.size) - 1);
      if (const std::string start = quoted(data); !start.empty())
        text += ' ' + start;
    }
    if (flags & tcp::flag::fin)
      text += "  FIN";
    if (flags & tcp::flag::rst)
      text += "  RST";
    if (again)
      text += " AGAIN";
    if (flags & tcp::flag::ack)
      text += "  has all before " + std::to_string(acknowledged) + further;
    if (flags & tcp::flag::rst) // whose window says nothing
      return text;
    return text + "  window " + std::to_string(window) + (window_scaled ? "" : " or more");
  }
};
// What a message is: a TCP segment, a sentence that is ready, or a datagram's payload, for
// which the test may have words of its own.
struct datagram_line {
  std::string ends; // "UDP 10.0.0.1:68 -> ...", or empty when the line names them already
  std::vector<std::byte> bytes;
};
using content = std::variant<std::string, tcp_line, datagram_line>;

// "02:00:00:00:00:09" for a card's number in a passage.
std::string card_text(std::uint64_t number) {
  io::mac_address card{};
  for (std::size_t i = card.bytes.size(); i-- != 0; number >>= 8)
    card.bytes[i] = static_cast<std::uint8_t>(number);
  return io::text(card).c_str();
}

} // namespace

struct story_line {
  std::uint64_t number = 0; // in the story, from 0
  vtr::time::instant when;
  bool note = false;
  bool frame = false;
  std::uint64_t from = 0, to = 0; // as in passage
  content what{};
  unsigned copies = 1;
  vtr::time::instant arrives[2]{};
  bool overtakes = false, damaged = false;
  std::uint64_t passage = 0;           // its number in the world
  landing refused = landing::taken;    // as in passage
  unsigned landed = 0, dropped = 0;    // copies that have arrived; and of these, that nobody got
  landing dropped_by = landing::taken; // the last of those

  // " arrives at ...", as far as the clock has come.
  [[nodiscard]] std::string arrival(vtr::time::instant now) const {
    unsigned ahead = 0; // that are still on their way
    for (unsigned i = landed; i < copies; ++i)
      ahead += arrives[i] > now;
    std::string text = ahead == copies ? "  would arrive " : "  arrives ";
    if (copies == 2 && ahead != 1)
      text += "TWICE, ";
    text += "at " + seconds_text({arrives[0].ns});
    if (copies == 2)
      text += (ahead == 1 ? ", and again would at " : " and ") + seconds_text({arrives[1].ns});
    return text;
  }
  // What became of it.
  [[nodiscard]] std::string fate(vtr::time::instant now) const {
    if (refused == landing::nobody) // but a card that reads every frame, as a bridge does, may
      return (to == from ? "  no other card has the address " : "  no card has the address ") +
             card_text(to);
    if (refused == landing::queue_full)
      return "  NOT SENT: the queue of its card is full";
    std::string text = copies == 0 ? "  LOST" : arrival(now);
    if (overtakes)
      text += ", BEFORE an earlier one";
    if (damaged)
      text += ", DAMAGED";
    if (dropped != 0)
      text += std::string(", DROPPED") + (dropped < copies ? " once: " : ": ") +
              (dropped_by == landing::nobody ? "nobody listens there" : "the queue there is full");
    return text;
  }
};

class story {
public:
  // Keeps every line from now on, not only the latest.
  void keep_all() noexcept { all_ = true; }

  void add(story_line line) {
    line.number = lines_++;
    auto& list = line.note ? notes_ : messages_;
    list.push_back(std::move(line));
    if (!all_ && list.size() > kept_lines)
      list.pop_front();
  }
  // One of its messages has arrived.
  void landed(std::uint64_t passage, landing how) {
    for (std::size_t i = messages_.size(); i-- != 0 && messages_[i].passage >= passage;)
      if (story_line& line = messages_[i]; line.passage == passage) {
        ++line.landed;
        if (how != landing::taken) {
          ++line.dropped;
          line.dropped_by = how;
        }
        return;
      }
  }
  // What a frame carries. The numbers of a TCP connection begin with its SYN, so every frame
  // of the run comes through here, one that is not `sent` too.
  content heard(std::span<const std::byte> frame, bool sent) {
    sent_ = sent;
    const auto link = ethernet::parse(frame);
    if (!link)
      return std::to_string(frame.size()) + " bytes that are no frame";
    const auto rest = frame.subspan(ethernet::header_size);
    if (link->type == ethernet::type_arp)
      return arp_words(rest);
    if (link->type == ethernet::type_ipv4)
      if (const auto in = ip::parse(rest, ip::verify::no))
        return packet(*in, in->h.protocol, in->h.is_fragment());
    if (link->type == ethernet::type_ipv6)
      if (const auto in = ip::v6::parse(rest))
        return packet(*in, in->h.next_header, in->h.next_header == ip::v6::next::fragment);
    char type[48];
    std::snprintf(type, sizeof type, "%zu bytes of type %04x", rest.size(), unsigned{link->type});
    return type;
  }

  [[nodiscard]] std::string words(const story_line& line, vtr::time::instant now) const {
    char time[32];
    std::snprintf(time, sizeof time, "%9.3f s  ", seconds_of(line.when));
    if (line.note)
      return time + std::get<std::string>(line.what) + '\n';
    std::string text = time + ways(line);
    if (const auto* tcp = std::get_if<tcp_line>(&line.what))
      text += tcp->words();
    else if (const auto* sentence = std::get_if<std::string>(&line.what))
      text += *sentence;
    else
      text += datagram_words(std::get<datagram_line>(line.what));
    return text + line.fate(now) + '\n';
  }
  // The latest lines in their order, with a mark where others were; told at `now`.
  [[nodiscard]] std::string words(vtr::time::instant now) const {
    std::string text;
    std::uint64_t next = 0;
    const auto gap = [&](std::uint64_t upto) {
      if (upto != next)
        text += "              ... " + std::to_string(upto - next) +
                (upto - next == 1 ? " line ...\n" : " lines ...\n");
    };
    auto note = notes_.begin();
    auto message = messages_.begin();
    while (note != notes_.end() || message != messages_.end()) {
      const bool first =
          message == messages_.end() || (note != notes_.end() && note->number < message->number);
      const story_line& line = first ? *note++ : *message++;
      gap(line.number);
      text += words(line, now);
      next = line.number + 1;
    }
    gap(lines_);
    return text;
  }
  [[nodiscard]] bool cut() const noexcept { return lines_ != notes_.size() + messages_.size(); }

  std::map<std::uint64_t, std::string> sockets, cards; // the names, by the numbers of passage
  std::function<std::string(std::span<const std::byte>)> explained;

private:
  static std::string arp_words(std::span<const std::byte> bytes) {
    const auto arp = ethernet::parse_arp(bytes);
    if (!arp)
      return "ARP that is not for IPv4";
    const std::string sender = io::text(arp->sender_ip).c_str();
    if (arp->op == ethernet::arp_op::reply)
      return "ARP " + sender + " is at " + io::text(arp->sender_mac).c_str();
    if (arp->sender_ip == arp->target_ip)
      return "ARP announces " + sender;
    return "ARP " + sender + " asks who has " + io::text(arp->target_ip).c_str();
  }
  static std::string icmp_words(std::span<const std::byte> bytes, bool six) {
    const auto type = bytes.empty() ? 0u : std::to_integer<unsigned>(bytes[0]);
    const std::pair<unsigned, const char*> four_names[] = {
        {0, "echo reply"}, {3, "unreachable"}, {8, "echo request"}, {11, "time exceeded"}};
    const std::pair<unsigned, const char*> six_names[] = {{1, "unreachable"},
                                                          {2, "packet too big"},
                                                          {3, "time exceeded"},
                                                          {128, "echo request"},
                                                          {129, "echo reply"},
                                                          {133, "router solicitation"},
                                                          {134, "router advertisement"},
                                                          {135, "neighbor solicitation"},
                                                          {136, "neighbor advertisement"},
                                                          {143, "multicast listener report"}};
    const auto names = six ? std::span<const std::pair<unsigned, const char*>>(six_names)
                           : std::span<const std::pair<unsigned, const char*>>(four_names);
    for (const auto& [number, name] : names)
      if (number == type)
        return name;
    return "type " + std::to_string(type);
  }

  template <class Parsed>
  content packet(const Parsed& in, unsigned protocol, bool fragment) {
    constexpr bool six = std::same_as<Parsed, ip::v6::parsed>;
    const std::string ends =
        std::string(io::text(in.h.source).c_str()) + " -> " + io::text(in.h.destination).c_str();
    if (fragment)
      return "IP " + ends + "  a fragment of " + std::to_string(in.payload.size()) + " bytes";
    if (protocol == ip::proto::tcp)
      if (const auto got = tcp::parse(in, ip::verify::no))
        return tcp_words(got->from, got->to, got->segment);
    if (protocol == ip::proto::udp)
      if (const auto got = udp::parse(in, ip::verify::no))
        return datagram_line{std::string("UDP ") + io::text(got->from).c_str() + " -> " +
                                 io::text(got->to).c_str(),
                             {got->payload.begin(), got->payload.end()}};
    if (protocol == (six ? unsigned{ip::v6::next::icmp6} : unsigned{ip::proto::icmp}))
      return (six ? "ICMPv6 " : "ICMP ") + ends + "  " + icmp_words(in.payload, six);
    return "IP " + ends + "  protocol " + std::to_string(protocol) + ", " +
           std::to_string(in.payload.size()) + " bytes";
  }

  template <class Endpoint>
  tcp_line tcp_words(const Endpoint& from, const Endpoint& to, const tcp::segment& s) {
    tcp_line line{.from = io::text(from).c_str(), .to = io::text(to).c_str()};
    way& mine = ways_[{line.from, line.to}];
    way& theirs = ways_[{line.to, line.from}];
    const way before[2] = {mine, theirs};
    if (s.has(tcp::flag::syn) && !(mine.from_syn && s.sequence.v == mine.start))
      mine = {.from_syn = true, .start = s.sequence.v, .next = s.sequence.v};
    // Of a connection that was there before the story began, the first that is heard is 1.
    if (mine.start == mine.next && !mine.from_syn)
      mine = {.start = s.sequence.v - 1, .next = s.sequence.v};
    if (s.has(tcp::flag::ack) && theirs.start == theirs.next && !theirs.from_syn)
      theirs = {.start = s.acknowledgment.v - 1, .next = s.acknowledgment.v};
    const tcp::seq end = s.sequence + s.length();
    line.again = s.length() != 0 && s.sequence < tcp::seq{mine.next};
    if (tcp::seq{mine.next} < end)
      mine.next = end.v;
    line.first = mine.count(s.sequence.v);
    line.acknowledged = theirs.count(s.acknowledgment.v);
#if VTR_TCP_SACK
    for (const auto& block : std::span(s.sack).first(s.sack_count))
      line.further += " and " + std::to_string(theirs.count(block.begin.v)) + " to " +
                      std::to_string(theirs.count(block.end.v) - 1);
#endif
    // Scaled when both sides offered it, and never in a SYN (RFC 7323 2.2).
    if (s.has(tcp::flag::syn))
      mine.shift = s.wscale;
    const bool scaled = !s.has(tcp::flag::syn) && mine.shift >= 0 && theirs.shift >= 0;
    line.window = std::uint32_t{s.window} << (scaled ? mine.shift : 0);
    line.window_scaled = s.has(tcp::flag::syn) || (mine.from_syn && theirs.from_syn);
    line.flags = s.flags;
    line.data = excerpt(s.payload);
    if (!sent_) { // the same bytes come once more, and not again
      mine = before[0];
      theirs = before[1];
    }
    return line;
  }

  [[nodiscard]] std::string named(std::uint64_t end, bool frame) const {
    const auto& names = frame ? cards : sockets;
    if (const auto it = names.find(end); it != names.end())
      return it->second;
    if (!frame)
      return io::text(io::ipv4_endpoint{io::ipv4_address{static_cast<std::uint32_t>(end >> 16)},
                                        static_cast<std::uint16_t>(end)})
          .c_str();
    return {}; // what the frame carries says who
  }
  [[nodiscard]] std::string ways(const story_line& line) const {
    const std::string from = named(line.from, line.frame), to = named(line.to, line.frame);
    return from.empty() || to.empty() ? std::string() : from + " -> " + to + "  ";
  }
  [[nodiscard]] std::string datagram_words(const datagram_line& line) const {
    std::string text = line.ends.empty() ? "" : line.ends + "  ";
    if (explained)
      if (const std::string own = explained(line.bytes); !own.empty())
        return text + own;
    return text + bytes_words(excerpt(line.bytes));
  }

  struct way {               // one direction of a TCP connection
    bool from_syn = false;   // its SYN was heard
    std::uint32_t start = 0; // the number of its SYN, or the one before the first heard
    std::uint32_t next = 0;  // the first that it has not used; `start` when none was heard
    int shift = -1;          // of its windows, as its SYN offers it; -1: none

    // Below 0 for what is older than the first heard.
    [[nodiscard]] std::int64_t count(std::uint32_t number) const noexcept {
      const std::uint32_t from_start = number - start;
      return from_syn ? std::int64_t{from_start}
                      : std::int64_t{static_cast<std::int32_t>(from_start)};
    }
  };
  bool all_ = false;
  bool sent_ = true;        // what heard() is given
  std::uint64_t lines_ = 0; // so far, those that are gone too
  std::deque<story_line> notes_, messages_;
  std::map<std::pair<std::string, std::string>, way> ways_;
};

shown::shown(double value) {
  char digits[32];
  std::snprintf(digits, sizeof digits, "%g", value);
  text = digits;
}
shown::shown(vtr::time::duration value) : text(seconds_text(value)) {}
shown::shown(std::byte value) {
  char digits[8];
  std::snprintf(digits, sizeof digits, "%02x", std::to_integer<unsigned>(value));
  text = digits;
}

std::string filled(std::string_view text, std::initializer_list<shown> values) {
  std::string out;
  for (const shown& value : values) {
    const std::size_t place = text.find("{}");
    out += text.substr(0, place);
    text = place == text.npos ? std::string_view() : text.substr(place + 2);
    if (place == text.npos)
      out += ' ';
    out += value.text;
  }
  return out.append(text);
}

} // namespace detail

trial::trial(std::uint64_t seed)
    : seed_(seed), dice_(seed ^ 0x9d5c1fb0c3a7e2d1ull), story_(new detail::story) {}

trial::~trial() {
  if (world_ != nullptr)
    world_->watch(nullptr);
  delete story_;
}

vtr::time::duration trial::between(vtr::time::duration a, vtr::time::duration b) noexcept {
  VTR_ASSERT(a <= b);
  return a + vtr::time::duration{
                 static_cast<std::int64_t>(dice_.below(static_cast<std::uint64_t>((b - a).ns)))};
}

void trial::watch(world& w) noexcept {
  watch_own(w);
  watch_asked_ = true;
}
void trial::watch_own(world& w) noexcept {
  if (world_ != nullptr)
    world_->watch(nullptr);
  world_ = &w;
  first_passage_ = 0;
  w.watch(this);
}
void trial::ended() noexcept { world_ = nullptr; }

void trial::name(io::ipv4_endpoint end, std::string_view who) {
  story_->sockets[std::uint64_t{end.address().value} << 16 | end.port()] = who;
}
void trial::name(const io::mac_address& end, std::string_view who) {
  std::uint64_t number = 0;
  for (const std::uint8_t byte : end.bytes)
    number = number << 8 | byte;
  story_->cards[number] = who;
}
void trial::explain(std::function<std::string(std::span<const std::byte>)> words) {
  story_->explained = std::move(words);
}

void trial::fold(std::uint64_t number) noexcept {
  for (int byte = 0; byte < 8; ++byte, number >>= 8)
    kind_ = (kind_ ^ (number & 0xff)) * 0x100000001b3ull; // FNV-1a
}

void trial::note_line(std::string text) {
  const vtr::time::instant now = world_ != nullptr ? world_->now() : vtr::time::instant{};
  fold(static_cast<std::uint64_t>(now.ns));
  for (const char c : text)
    fold(static_cast<unsigned char>(c));
  story_->add({.when = now, .note = true, .what = std::move(text)});
}
void trial::happens(std::string_view what) {
  planned_.insert_or_assign(std::string(what), true);
  note_line(std::string(what));
}

bool trial::passed(const passage& p) noexcept {
  if (first_passage_ == 0)
    first_passage_ = p.number;
  // Every port of a segment hears every frame; one for another port alone is no message.
  if (p.frame && p.bytes.size() >= ethernet::header_size) {
    std::uint64_t meant = 0;
    for (const std::byte b : p.bytes.first(6))
      meant = meant << 8 | std::to_integer<std::uint64_t>(b);
    const bool to_a_group = (p.bytes[0] & std::byte{1}) != std::byte{0};
    if (!to_a_group && meant != p.to)
      return false;
  }
  const vtr::time::instant now = world_->now();
  detail::story_line line{.when = now,
                          .frame = p.frame,
                          .from = p.from,
                          .to = p.to,
                          .copies = p.copies,
                          .damaged = p.damaged,
                          .passage = p.number,
                          .refused = p.refused};
  const bool sent = p.refused != landing::queue_full;
  for (unsigned i = 0; i < p.copies; ++i)
    line.arrives[i] = now + p.late[i];
  if (p.copies == 2 && line.arrives[1] < line.arrives[0])
    std::swap(line.arrives[0], line.arrives[1]);
  if (p.copies != 0) {
    // By their first copies: one between the two of an earlier message comes after it.
    vtr::time::instant& last = last_arrival_[{p.from, p.to}];
    line.overtakes = line.arrives[0] < last;
    last = std::max(last, line.arrives[0]);
  }
  ++seen_.messages;
  seen_.lost += p.copies == 0 && p.refused == landing::taken;
  seen_.dropped += p.refused != landing::taken;
  seen_.twice += p.copies == 2;
  seen_.overtaken += line.overtakes;
  seen_.damaged += p.damaged;
  for (const std::uint64_t fact :
       {static_cast<std::uint64_t>(now.ns), p.from, p.to, std::uint64_t{p.bytes.size()},
        std::uint64_t{p.copies}, static_cast<std::uint64_t>(p.late[0].ns)})
    fold(fact);
  if (p.frame)
    line.what = story_->heard(p.bytes, sent);
  else
    line.what = detail::datagram_line{{}, {p.bytes.begin(), p.bytes.end()}};
  story_->add(std::move(line));
  return p.copies != 0;
}
void trial::landed(std::uint64_t number, landing how) noexcept {
  if (first_passage_ == 0 || number < first_passage_)
    return; // sent when another trial, or none, was watching
  story_->landed(number, how);
  if (how == landing::taken)
    return;
  ++seen_.dropped;
  fold(static_cast<std::uint64_t>(how));
}

std::string trial::told(const std::string& rule, bool whole) const {
  char end[48] = "";
  if (world_ != nullptr)
    std::snprintf(end, sizeof end, "%9.3f s  the rule is broken\n",
                  detail::seconds_of(world_->now()));
  // Of a world that has ended, what had not arrived never will.
  const vtr::time::instant now = world_ != nullptr ? world_->now() : vtr::time::instant{};
  std::string text = "seed " + std::to_string(seed_) + " breaks the rule \"" + rule + "\"\n" +
                     story_->words(now) + end;
  if (watch_asked_ && seen_.messages == 0)
    text += "No message was heard in the world that watch() names.\n";
  if (story_->cut() && !whole)
    text += "The whole story: VTR_SEED=" + std::to_string(seed_) + '\n';
  else if (search_ != nullptr && !whole)
    text += "Again: VTR_SEED=" + std::to_string(seed_) + '\n';
  return text;
}

void trial::keep_whole_story() noexcept { story_->keep_all(); }

void trial::broken(std::string rule) {
  if (search_ != nullptr)
    search_->broken(*this, std::move(rule));
  // Outside a search nobody goes on for it.
  std::fputs(told(rule, false).c_str(), stderr);
  std::fflush(stderr);
  std::abort();
}

} // namespace vtr::sim
