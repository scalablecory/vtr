// What a lookup may say, against a plain model, over all small cases: two and three servers, what
// each does, how the list of servers changes meanwhile and when, one lookup or two, and a first
// server that is known to be silent, or was until just now. The model looks only at what the
// servers saw:
//
// - "There is no such name" is given when a server of the list as it is now has said so, and each
//   before that one has failed, was silent to the end, or is known as silent at that moment.
// - One that is known as silent, or has failed, is not asked for its word on another's "no", nor is
//   one after that. One that failed is not asked again at once.
// - It is remembered as long as its server allows when the first server of the list said it, and
//   else for a second, as a failure is, or until one before it is heard. A found address is
//   remembered whoever gave it.
// - A lookup fails only when every server of the list has been asked, the silent ones three times,
//   and one that failed once more after another was silent.
//
// One difference between the orders: as_given does not know who is silent from one lookup to the
// next, so for a "no" it takes a server for silent that has missed one question of this lookup.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/dns/testing/server.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/net/testing/stop_sweep.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using dns::testing::server_script;
using net::testing::addr;

namespace {

using sockets = net::legacy::udp_socket_source;
template <class Order>
using resolver_of =
    dns::resolver<sockets, exec::executor, 8, alloc::default_pool, dns::no_streams, Order>;

enum class does : std::uint8_t {
  yes,
  no,
  fails,
  once_silent_yes,
  once_silent_no,
  silent,
  once_fails_yes
};
constexpr std::array manners{does::yes,
                             does::no,
                             does::fails,
                             does::once_silent_yes,
                             does::once_silent_no,
                             does::silent,
                             does::once_fails_yes};
constexpr std::array manner_names{"yes",
                                  "no",
                                  "fails",
                                  "silent once, then yes",
                                  "silent once, then no",
                                  "silent",
                                  "fails once, then yes"};

// How the list changes. A server that comes is the last of `is`.
enum class change : std::uint8_t { none, one_before, one_behind, first_gone, last_gone };
constexpr std::array changes{change::none, change::one_before, change::one_behind,
                             change::first_gone, change::last_gone};
constexpr std::array change_names{"none", "one before", "one behind", "first gone", "last gone"};

// What is known of the first server when the lookups begin.
enum class first_was : std::uint8_t { unknown, silent, silent_five_minutes_ago };
constexpr std::array firsts{first_was::unknown, first_was::silent,
                            first_was::silent_five_minutes_ago};
constexpr std::array first_names{"", ", the first known as silent",
                                 ", the first silent five minutes ago"};

struct one_case {
  std::array<does, 3> is{};
  std::size_t servers = 2; // of `is`, with the one that comes
  change then = change::none;
  unsigned at_question = 1; // the change comes with this question of all
  bool on_its_way = false;  // while it is out, and not before it
  first_was first = first_was::unknown;
  std::optional<duration> second{}; // so long after the first another lookup begins

  [[nodiscard]] std::string text() const {
    std::string out;
    for (std::size_t i = 0; i < servers; ++i)
      out += std::string(i == 0 ? "[" : ", ") + manner_names[static_cast<std::size_t>(is[i])];
    out += std::string("], change: ") + change_names[static_cast<std::size_t>(then)];
    if (then != change::none)
      out += (on_its_way ? " while question " : " after question ") + std::to_string(at_question);
    out += first_names[static_cast<std::size_t>(first)];
    if (second)
      out += ", another lookup after " + std::to_string(second->ns / 1'000'000) + " ms";
    return out;
  }
};

enum class came : std::uint8_t { yes, no, failure, silence };
struct question {
  instant at{};
  std::size_t server = 0;
  std::size_t lookup = 0;
  came what = came::silence;
};

// The two lookups that are looked at, and the two before them.
constexpr std::array names{"one.test", "two.test", "before1.test", "before2.test"};

template <class Order>
struct world {
  static constexpr bool looks = std::is_same_v<Order, dns::silent_last_renewed>;

  explicit world(const one_case& how) : is_(how) {
    for (std::size_t i = 0; i < is_.servers; ++i) {
      net::stack& host = sim.add_host(static_cast<std::uint8_t>(i + 2)).net;
      sim.ex.spawn(serve(*this, host, i));
    }
    const bool comes = is_.then == change::one_before || is_.then == change::one_behind;
    for (std::size_t i = 0; i + (comes ? 1 : 0) < is_.servers; ++i)
      list.push_back(i);
    set();
  }
  ~world() {
    stop.request_cancel();
    (void)sim.run_until([&] { return sim.ex.stats().live_tasks == 0; }, seconds(60));
  }

  void set() {
    std::vector<io::ipv4_endpoint> now;
    for (const std::size_t i : list)
      now.push_back({addr(static_cast<std::uint8_t>(i + 2)), dns::server_port});
    asked.set_servers(now);
  }
  void change_when(bool on_its_way) {
    if (!started || changed_at || is_.then == change::none || is_.on_its_way != on_its_way ||
        seen.size() - before != is_.at_question)
      return;
    changed_at = sim.ex.now();
    list_before = list;
    if (is_.then == change::one_before)
      list.insert(list.begin(), is_.servers - 1);
    else if (is_.then == change::one_behind)
      list.push_back(is_.servers - 1);
    else if (is_.then == change::first_gone)
      list.erase(list.begin());
    else
      list.pop_back();
    set();
  }
  static void look(void* who) noexcept { static_cast<world*>(who)->change_when(false); }

  came reply_of(std::size_t server, std::size_t lookup) {
    if (lookup >= 2) // before: the first is silent, and the others know the names
      return server == 0 ? came::silence : came::yes;
    const bool once_asked = std::exchange(asked_before[server], true);
    switch (is_.is[server]) {
    case does::yes:
      return came::yes;
    case does::no:
      return came::no;
    case does::fails:
      return came::failure;
    case does::once_silent_yes:
      return once_asked ? came::yes : came::silence;
    case does::once_silent_no:
      return once_asked ? came::no : came::silence;
    case does::once_fails_yes:
      return once_asked ? came::yes : came::failure;
    case does::silent:
      break;
    }
    return came::silence;
  }
  static task<void> serve(world& self, net::stack& host, std::size_t at) {
    fixed_buffer_pool<2048, 4> buffers;
    auto socket = host.udp_bind(dns::server_port);
    while (!self.stop.requested()) {
      auto query = co_await socket.receive_from(buffers.try_acquire(), self.stop.token());
      if (!query.status)
        continue;
      const auto from = query.status->source;
      dns::reader in(query.buffer.bytes());
      const auto header = in.read_header();
      dns::reader::question what;
      VTR_ASSERT(header && in.read_question(what));
      std::size_t lookup = 0;
      for (dns::name each; !each.assign(names[lookup]) || !equal(each, what.qname);)
        ++lookup;
      const came how = self.reply_of(at, lookup);
      self.seen.push_back({self.sim.ex.now(), at, lookup, how});
      self.change_when(true);
      if (how == came::silence)
        continue;
      server_script script;
      script.negative_ttl = 3600;
      if (how == came::yes)
        script.hosts[0] = {names[lookup], addr(80), 3600};
      if (how == came::failure)
        script.mode = server_script::reply::server_failure;
      query.buffer = {};
      lease out = buffers.try_acquire();
      out.commit(static_cast<std::uint32_t>(
          dns::testing::build_reply(script, header->id, what, out.spare())));
      (void)co_await socket.send_to(std::move(out), from, self.stop.token());
    }
  }
  static task<void> resolve(world& self, std::size_t lookup, duration later) {
    if (later > duration{})
      co_await io::pause_until(self.sim.ex, self.sim.ex.now() + later, self.stop.token());
    self.told[lookup] = co_await self.asked.resolve(names[lookup], dns::type_a);
    self.ended[lookup] = self.sim.ex.now();
    self.list_then[lookup] = self.list;
  }
  static task<void> once_more(world& self, std::size_t lookup) {
    self.again[lookup] = co_await self.asked.resolve(names[lookup], dns::type_a, self.stop.token());
  }
  void run() {
    if (is_.first != first_was::unknown)
      for (const std::size_t lookup : {std::size_t{2}, std::size_t{3}})
        VTR_ASSERT(sim.run(resolve(*this, lookup, {}), seconds(60)));
    if (is_.first == first_was::silent_five_minutes_ago)
      net::testing::detail::run_for(sim, seconds(301));
    before = seen.size();
    started = true;
    if constexpr (looks)
      asked.look_before_each(look, this);
    sim.ex.spawn(resolve(*this, 0, {}));
    if (is_.second)
      sim.ex.spawn(resolve(*this, 1, *is_.second));
    VTR_ASSERT(sim.run_until([&] { return told[0] && (!is_.second || told[1]); }, seconds(200)));
  }
  // Whether the memory has the answer to `lookup`'s name.
  [[nodiscard]] bool remembers(std::size_t lookup) {
    sim.ex.spawn(once_more(*this, lookup));
    (void)sim.run_until([&] { return again[lookup].has_value(); }, microseconds(1));
    return again[lookup] && again[lookup]->from_cache;
  }

  const one_case is_;
  net::testing::sim_network sim;
  net::stack& client = sim.add_host(1).net;
  const duration one_trip = sim.seg.config().latency; // of a packet over the cable
  io::cancel_source stop;
  fixed_buffer_pool<2048, 8> pool;
  sockets source{net::udp_socket_source{&client}};
  resolver_of<Order> asked{source, sim.ex, pool, dns::config{.seed = random::key{7, 7}}};
  std::vector<std::size_t> list;        // as it is now
  std::vector<std::size_t> list_before; // as it was before `changed_at`
  std::vector<question> seen;
  std::size_t before = 0; // so many of `seen` are of the lookups before
  std::array<bool, 3> asked_before{};
  bool started = false;
  std::optional<instant> changed_at;
  std::array<std::optional<dns::result>, 4> told, again;
  std::array<instant, 4> ended{};
  std::array<std::vector<std::size_t>, 4> list_then;
};

// The model: what is known of one server when a lookup ends, or at another moment `end` of it.
struct known_of {
  unsigned times = 0; // that this lookup asked it
  came last = came::silence;
  instant asked_at{};          // its last question; after silence the same packet goes out again
  bool as_silent = false;      // or perhaps, when two things happen in the same moment
  bool surely_silent = false;  // the same without the perhaps
  bool another_silent = false; // was, in this lookup, since this one was asked last
};
template <class Order>
known_of about(const world<Order>& in, std::size_t server, std::size_t lookup, instant end) {
  known_of out;
  unsigned missed = 0, surely_missed = 0;
  instant asked_last{};
  const question* before = nullptr; // this lookup's last, to whichever server
  for (std::size_t i = 0; i < in.seen.size(); ++i) {
    const question& each = in.seen[i];
    if (each.at > end)
      continue;
    const bool mine = each.lookup == lookup;
    const question* const last = mine ? std::exchange(before, &each) : nullptr;
    if (each.server != server) {
      out.another_silent |= mine && each.what == came::silence;
      continue;
    }
    asked_last = each.at;
    if (mine) {
      out.another_silent = false;
      if (last == nullptr || last->server != server || last->what != came::silence)
        out.asked_at = each.at;
      ++out.times;
      out.last = each.what;
    }
    // Its lookup learned how the question ended when it sent its next one, or by its end.
    instant learned = in.ended[each.lookup];
    for (std::size_t next = in.seen.size(); next-- > i + 1;)
      if (in.seen[next].lookup == each.lookup)
        learned = in.seen[next].at - in.one_trip;
    if (each.what == came::silence) {
      missed += learned <= end ? 1 : 0;
      surely_missed += learned < end || (mine && learned == end) ? 1 : 0;
    } else {
      surely_missed = 0;
      if (learned < end || mine)
        missed = 0;
    }
  }
  if constexpr (std::is_same_v<Order, dns::as_given>) {
    out.as_silent = out.surely_silent = out.times != 0 && out.last == came::silence;
  } else {
    out.as_silent = missed >= 2 && end - asked_last < minutes(5);
    out.surely_silent = surely_missed >= 2 && end - asked_last < minutes(5);
  }
  return out;
}

// A question of the lookup that could tell it nothing, or nullptr.
template <class Order>
const char* asked_in_vain(const world<Order>& in, std::size_t lookup) {
  for (const question& each : in.seen) {
    if (each.lookup != lookup)
      continue;
    const instant sent = each.at - in.one_trip;
    const known_of then = about(in, each.server, lookup, sent);
    const bool had_failed = then.times != 0 && then.last == came::failure;
    if (had_failed && !then.another_silent)
      return "it asked one again at once that could not say";
    const auto& list = in.changed_at && sent < *in.changed_at ? in.list_before : in.list;
    bool before = true; // the server that it asked
    for (const std::size_t server : list) {
      if (server == each.server) {
        before = false;
        continue;
      }
      const known_of said = about(in, server, lookup, sent);
      if (said.times == 0 || said.last != came::no)
        continue;
      if (before)
        return "with a no in hand it asked one that stands after that";
      if (then.surely_silent)
        return "with a no in hand it asked one that it knew as silent";
      if (had_failed)
        return "with a no in hand it asked one that could not say";
    }
  }
  return nullptr;
}

// What the lookup did against the rule; empty when it kept it.
template <class Order>
std::string broken(const world<Order>& in, std::size_t lookup, bool remembered) {
  const dns::result& told = *in.told[lookup];
  const instant end = in.ended[lookup];
  // What was asked for before the list changed is not kept, or no more.
  const auto fresh = [&](const known_of& each) {
    return !in.changed_at || each.asked_at > *in.changed_at;
  };
  unsigned in_all = 0;
  bool found = false, found_fresh = false;
  for (std::size_t i = 0; i < in.is_.servers; ++i) {
    const known_of each = about(in, i, lookup, end);
    in_all += each.times;
    if (each.times > 3)
      return "it asked one server " + std::to_string(each.times) + " times";
    if (each.times != 0 && each.last == came::yes) {
      found = true;
      found_fresh = fresh(each);
    }
  }
  if (in_all > 9)
    return "it asked more than nine questions";
  if (const char* const what = asked_in_vain(in, lookup))
    return what;
  if (told.code == dns::status::ok) {
    if (!found)
      return "it found an address that nobody gave";
    if (remembered != found_fresh)
      return remembered ? "an address of before the list changed is remembered"
                        : "the address that it found is not remembered";
    return {};
  }

  std::vector<known_of> of;
  for (const std::size_t i : in.list_then[lookup])
    of.push_back(about(in, i, lookup, end));
  const auto first_no = static_cast<std::size_t>(
      std::ranges::find_if(of, [](const known_of& each) { return each.last == came::no; }) -
      of.begin());
  if (told.code == dns::status::no_such_name) {
    if (first_no == of.size())
      return "no server that is there said no";
    for (std::size_t i = 0; i < first_no; ++i) {
      if (of[i].as_silent)
        continue;
      if (of[i].times == 0)
        return "its no is given, and one before was never asked";
      if (of[i].last == came::silence && of[i].times < 3)
        return "its no is given, and one before may still answer";
    }
    if (remembered && !fresh(of[first_no]))
      return "a no of before the list changed is remembered";
    if (first_no == 0)
      return !remembered && fresh(of[0]) ? "the first server's no is not remembered" : "";
    if (told.expires - end > seconds(1))
      return "its no is remembered for long, and the first server did not say it";
    const auto& list = in.list_then[lookup];
    const auto one_before_heard_since = [&](instant from) {
      return std::ranges::any_of(in.seen, [&](const question& each) {
        return each.at > from && (each.what == came::yes || each.what == came::no) &&
               std::ranges::find(list, each.server) - list.begin() <
                   static_cast<std::ptrdiff_t>(first_no);
      });
    };
    if (!remembered && fresh(of[first_no]) && !one_before_heard_since(end - in.one_trip * 2) &&
        in.sim.ex.now() < told.expires)
      return "its no is not remembered for a second";
    if (remembered && one_before_heard_since(end))
      return "its no is still remembered, and one before was heard";
    return {};
  }
  if (first_no != of.size())
    return std::string(dns::describe(told.code)) + ", though one said no";
  for (const known_of& each : of) {
    if (each.times == 0)
      return "it failed, and one was never asked";
    if (each.last == came::silence && each.times < 3)
      return "it failed, and one may still answer";
    if (each.last == came::failure && each.times < 3 && each.another_silent && in_all < 9)
      return "it failed, and did not ask one again that could not say when another was silent";
  }
  return {};
}

struct walked {
  int cases = 0, bad = 0;

  template <class Order>
  void take(const one_case& is) {
    ++cases;
    world<Order> in(is);
    in.run();
    for (std::size_t lookup = 0; lookup < (is.second ? 2u : 1u); ++lookup) {
      const std::string what = broken(in, lookup, in.remembers(lookup));
      if (what.empty())
        continue;
      if (++bad <= 10)
        vtr::testing::write(is.text() + ": lookup " + std::to_string(lookup + 1) + ": " + what +
                            "\n");
      return;
    }
  }
};

// All that `servers` servers may do, with each change of the list at each of the first three
// questions. A resolver that does not look before each question hears of it only while one is out.
template <class Order, class Each>
void walk(std::size_t servers, Each each) {
  const std::size_t thirds = servers == 3 ? manners.size() : 1;
  for (const does a : manners)
    for (const does b : manners)
      for (std::size_t c = 0; c < thirds; ++c)
        for (const change then : changes)
          for (const unsigned at : {1u, 2u, 3u})
            for (const bool on_its_way : {true, false}) {
              if (then == change::none && (at != 1 || !on_its_way))
                continue;
              if (!on_its_way && !world<Order>::looks)
                continue;
              each(one_case{.is = {a, b, manners[c]},
                            .servers = servers,
                            .then = then,
                            .at_question = at,
                            .on_its_way = on_its_way});
            }
}

} // namespace

TEST_CASE("dns rule: one lookup keeps the rule whatever two or three servers do, however their "
          "list changes, and whatever is known of the first") {
  walked all;
  for (const std::size_t servers : {2u, 3u})
    walk<dns::silent_last_renewed>(servers, [&](one_case is) {
      for (const first_was first : firsts) {
        is.first = first;
        all.take<dns::silent_last_renewed>(is);
      }
    });
  CHECK_EQ(all.bad, 0);
  CHECK_EQ(all.cases, 3 * 25 * (49 + 343));
}

TEST_CASE("dns rule: of two lookups at once each keeps the rule, whatever two servers do and "
          "whatever the one learns of them for the other") {
  walked all;
  walk<dns::silent_last_renewed>(2, [&](one_case is) {
    for (const auto later : {0, 1, 1000, 1999, 2001})
      for (const first_was first : firsts) {
        is.second = milliseconds(later);
        is.first = first;
        all.take<dns::silent_last_renewed>(is);
      }
  });
  CHECK_EQ(all.bad, 0);
  CHECK_EQ(all.cases, 5 * 3 * 25 * 49);
}

TEST_CASE("dns rule: a resolver that asks its servers as they were given keeps the same rule, but "
          "takes a server for silent that has missed one question of the lookup") {
  walked all;
  for (const std::size_t servers : {2u, 3u})
    walk<dns::as_given>(servers, [&](const one_case& is) { all.take<dns::as_given>(is); });
  CHECK_EQ(all.bad, 0);
  CHECK_EQ(all.cases, 13 * (49 + 343));
}
