// Random networks of devices that keep to RFC 6762, and a simple model of what a program should
// see of them, against service_book: three links, two families, two types, a few names that the
// devices share. A `world` is one such network with its book; step() lets something happen in it
// and waits until everything about it has been said, and wrong() compares.
//
// The devices are honest: they announce what is new, answer what is asked, and say goodbye to a
// host name that they give up (10.1). One that falls silent is given the time that its records
// have. What strangers can do otherwise is the fuzz target's work.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <new>
#include <optional>
#include <string>
#include <tuple>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/mdns/testing/browse_messages.hpp>
#include <vtr/neighbors/detail/service_book.hpp>

namespace neighbors_model {
using namespace vtr;
using mdns::testing::instance;
using mdns::testing::message;

inline constexpr int links = 3;
inline constexpr time::duration lateness = time::seconds(3); // see world::step
inline constexpr std::array types{"_ipp._tcp.local", "_printer._tcp.local"};
inline constexpr std::array labels{"Laser", "Ink", "Hall", "Attic"};
inline constexpr std::array hosts{"a.local", "b.local", "c.local", "d.local"};

struct options {
  std::uint32_t most = mdns::no_limit;
  bool refuses = false; // one block of memory in each step is refused
  bool slow = false;    // the program looks when it likes, and not when it is told to
};

// Refuses the `refuse`th block from now, once.
struct model_memory {
  int* refuse;
  long* refused;
  void* allocate(std::size_t n, std::size_t align) noexcept {
    if (*refuse > 0 && --*refuse == 0) {
      ++*refused;
      return nullptr;
    }
    return ::operator new(n, std::align_val_t{align < 16 ? 16 : align}, std::nothrow);
  }
  void deallocate(void* p, std::size_t, std::size_t align) noexcept {
    ::operator delete(p, std::align_val_t{align < 16 ? 16 : align});
  }
};

struct offer {
  int label, type, port, text;
  bool operator==(const offer&) const = default;
};
struct device {
  int id = 0;
  std::string host;
  bool alive = true;
  bool sparse = false; // answers with what was asked for alone
  // On each link: whether it is there, the last bytes of its addresses (0: none), and whether it
  // has a link-local one.
  std::array<bool, links> on{}, local{};
  std::array<int, links> four{}, six{};
  std::vector<offer> offers;
  bool operator==(const device&) const = default;

  [[nodiscard]] bool speaks(int link, bool ipv6) const {
    const auto at = static_cast<std::size_t>(link);
    return on[at] && (ipv6 ? local[at] || six[at] != 0 : four[at] != 0);
  }
};

inline io::ipv4_address address4(int link, int host) {
  return io::ipv4_address::from_octets(10, 0, static_cast<std::uint8_t>(link + 1),
                                       static_cast<std::uint8_t>(host));
}
inline io::ipv6_address address6(int link, int host) {
  return io::ipv6_address::from_groups(0x2001, 0xdb8, static_cast<std::uint16_t>(link + 1), 0, 0, 0,
                                       0, static_cast<std::uint16_t>(host));
}
inline io::ipv6_address link_local(int id) {
  return io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0,
                                       static_cast<std::uint16_t>(100 + id));
}
inline net::link_info link_of(int link) {
  net::link_info out{.number = static_cast<unsigned>(link + 1)};
  out.ipv4 = address4(link, 1);
  out.ipv4_prefix = 24;
  out.ipv6[0] = link_local(-99);
  out.ipv6_prefix[0] = 64;
  out.ipv6[1] = address6(link, 1);
  out.ipv6_prefix[1] = 64;
  out.ipv6_count = 2;
  return out;
}
inline std::string lower(std::string text) {
  for (char& c : text)
    c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
  return text;
}

// What a program sees of a service: name, address, type, host and text.
struct shown {
  std::string name, address, type, host, text;
  bool operator==(const shown&) const = default;
};
inline shown shown_of(const net::service& s) {
  return {lower(s.name), std::string(io::text(s.address)), s.type, lower(s.host),
          std::string(s.text["v"].value_or("-"))};
}

struct world {
  // A service of a device, as it is heard on one link over one family.
  struct seen {
    int id, link, type, rank;
    shown as;
    int part = 0;
  };
  using parts = std::vector<std::vector<seen>>;

  options how;
  std::uint64_t luck;
  int refuse = 0;
  long refused = 0;          // blocks, so far
  std::vector<int> spoke;    // devices, since the program last looked
  std::vector<int> hit;      // devices that a refusal concerned since the last comparison
  long excused = 0;          // how often such a one was gone, or had its poorer way, for that
  time::instant last_find{}; // when the program was last told of one that it did not know
  time::instant now = time::instant{} + time::seconds(1000);
  net::detail::service_book<model_memory> book;
  std::array<std::optional<std::size_t>, links> at{}; // the open links
  std::vector<device> devices;
  int next_id = 1;
  std::multimap<time::instant, std::function<void()>> later; // what devices are about to say
  time::instant next_look{};                                 // of a slow program
  std::map<std::string, shown> list;                         // of a program that goes by names
  std::map<std::string, int> count;                          // found and not gone, by name
  parts before;                                              // what the program saw before the step
  long news = 0;
  std::string fault; // the first thing that was wrong
  std::vector<std::string> log;

  world(std::uint64_t seed, const options& o)
      : how(o), luck(seed * 0x9e3779b97f4a7c15u + 7),
        book(net::service_kind{{"_ipp._tcp", "_printer._tcp"}}, o.most, {seed, 2},
             model_memory{&refuse, &refused}) {
    for (int i = 0; i < links; ++i)
      open(i);
  }

  int pick(int below) {
    luck ^= luck << 13;
    luck ^= luck >> 7;
    luck ^= luck << 17;
    return static_cast<int>((luck >> 20) % static_cast<unsigned>(below));
  }
  void say(const std::string& what) {
    log.push_back(std::to_string((now.ns / 1'000'000) - 1'000'000) + " ms " + what);
  }
  void wrong(const std::string& what) {
    say("FAULT: " + what);
    if (fault.empty())
      fault = what;
  }
  std::optional<std::size_t>& place(int link) { return at[static_cast<std::size_t>(link)]; }
  void open(int link) {
    for (int tries = 0; tries < 4 && !place(link); ++tries)
      try {
        place(link) = book.open(link_of(link), now);
      } catch (const out_of_space&) { // one block is refused, not the next
      }
  }
  device* by(int id) {
    const auto it = std::ranges::find(devices, id, &device::id);
    return it == devices.end() ? nullptr : &*it;
  }

  // ---------------------------------------------------------------- what the devices say

  void send(int link, bool ipv6, message what, int id) {
    if (!place(link))
      return;
    const auto view = what.bytes();
    const auto copy = std::make_unique<std::byte[]>(view.size()); // of that size, for ASan
    std::memcpy(copy.get(), view.data(), view.size());
    const long before_it = refused;
    book.heard(*place(link), {copy.get(), view.size()},
               ipv6 ? link_local(id) : io::ipv6_address::mapped(address4(link, 200 + id % 50)),
               now);
    spoke.push_back(id);
    if (refused != before_it)
      hit.push_back(id);
  }
  static void add_addresses(message& m, const device& d, int link, std::uint32_t ttl = 120) {
    const auto i = static_cast<std::size_t>(link);
    if (d.four[i] != 0)
      m.a(d.host.c_str(), address4(link, d.four[i]), ttl);
    if (d.six[i] != 0)
      m.aaaa(d.host.c_str(), address6(link, d.six[i]), ttl);
    if (d.local[i])
      m.aaaa(d.host.c_str(), link_local(d.id), ttl);
  }
  static dns::name name_of(const offer& o) {
    return instance(labels[static_cast<std::size_t>(o.label)],
                    types[static_cast<std::size_t>(o.type)]);
  }
  enum : unsigned { pointer = 1, place_record = 2, text_record = 4, all_records = 7 };
  static void add_offer(message& m, const offer& o, const device& d, unsigned which,
                        bool goodbye = false) {
    const dns::name name = name_of(o);
    const std::uint32_t longer = goodbye ? 0 : 4500;
    if ((which & pointer) != 0)
      m.ptr(name, longer, types[static_cast<std::size_t>(o.type)]);
    if ((which & place_record) != 0)
      m.srv(name, d.host.c_str(), static_cast<std::uint16_t>(o.port), goodbye ? 0 : 120);
    if ((which & text_record) != 0)
      m.txt(name, std::string("\3v=") + static_cast<char>('a' + o.text), longer);
  }
  // Calls `say(link, ipv6)` wherever the device is.
  template <class Say>
  static void everywhere(const device& d, Say say) {
    for (int link = 0; link < links; ++link)
      for (const bool ipv6 : {false, true})
        if (d.speaks(link, ipv6))
          say(link, ipv6);
  }
  void announce(const device& d, bool goodbye = false) {
    everywhere(d, [&](int link, bool ipv6) {
      message m;
      for (const offer& o : d.offers)
        add_offer(m, o, d, all_records, goodbye);
      add_addresses(m, d, link, goodbye ? 0 : 120);
      send(link, ipv6, m, d.id);
    });
  }
  // Now, and once more about a second later (8.3).
  void announce_twice(const device& d) {
    announce(d);
    later.emplace(now + time::milliseconds(1100), [this, id = d.id] {
      if (device* const it = by(id); it != nullptr && it->alive)
        announce(*it);
    });
  }
  // Whether the question says that the asker knows this service for long enough (7.1).
  static bool known(const mdns::testing::asked& q, const dns::name& name) {
    return std::ranges::any_of(q.known, [&](const auto& k) {
      return k.ttl >= 2250 && k.rdata.size() == name.size &&
             std::memcmp(k.rdata.data(), name.bytes, name.size) == 0;
    });
  }
  void answer(int link, bool ipv6, const mdns::testing::asked& q) {
    for (const device& d : devices) {
      if (!d.alive || !d.speaks(link, ipv6))
        continue;
      message m;
      bool any = false, addresses = false;
      for (const auto& each : q.questions) {
        for (const offer& o : d.offers) {
          const dns::name name = name_of(o);
          const char* const type = types[static_cast<std::size_t>(o.type)];
          unsigned which = 0;
          if (each.type == dns::type_ptr && equal(each.qname, mdns::testing::named(type)))
            which = known(q, name) ? 0u : d.sparse ? unsigned{pointer} : unsigned{all_records};
          else if (equal(each.qname, name))
            which = each.type == dns::type_srv ? unsigned{place_record} : unsigned{text_record};
          if (which == 0)
            continue;
          add_offer(m, o, d, which);
          any = true;
          addresses = addresses || !d.sparse;
        }
        if (equal(each.qname, mdns::testing::named(d.host.c_str())))
          addresses = any = true;
      }
      if (addresses)
        add_addresses(m, d, link);
      if (any)
        // Who has become another meanwhile, and has said so, does not say after that what it was.
        later.emplace(now + time::milliseconds(1 + pick(110)), [this, link, ipv6, m, was = d] {
          if (const device* const it = by(was.id); it != nullptr && *it == was)
            send(link, ipv6, m, was.id);
        });
    }
  }

  // ---------------------------------------------------------------- what the program does

  void look(bool all) {
    const long before_it = refused;
    for (int pieces = 0; !book.work(now, static_cast<unsigned>(1 + pick(5))); ++pieces)
      if (pieces > 100000)
        return wrong("the work has no end");
    if (refused != before_it) // for one of those of whom something is new
      hit.insert(hit.end(), spoke.begin(), spoke.end());
    spoke.clear();
    std::vector<shown> went;
    while (const auto one = book.take_news(all)) {
      ++news;
      const shown s = shown_of(*one);
      say(std::string(describe(one->what)) + " " + s.name + " " + s.address + " " + s.type + " " +
          s.host);
      int& there = count[s.name];
      if (one->what != net::service_change::found && there == 0)
        wrong("it was never found");
      if (one->what == net::service_change::gone) {
        --there;
        list.erase(s.name);
        went.push_back(s);
      } else {
        if (one->what == net::service_change::changed && there == 1 && list.contains(s.name))
          not_poorer(list.at(s.name), s);
        if (one->what == net::service_change::found) {
          ++there;
          last_find = now;
        }
        list[s.name] = s;
      }
    }
    for (const shown& s : went)
      truly_gone(s);
    if (book.next_news(now) <= now)
      wrong("news is due after a look");
  }
  // Whether a refusal concerned one of these since the last comparison. Only then may it be gone
  // for a while though it is there.
  bool excuse(const std::vector<seen>& part) {
    const bool yes = std::ranges::any_of(
        part, [&](const seen& p) { return std::ranges::find(hit, p.id) != hit.end(); });
    excused += yes ? 1 : 0;
    return yes;
  }
  static std::string address_of(const shown& s) { // without the port
    return s.address.substr(0, s.address.rfind(':'));
  }
  static bool is_way(const shown& s, const std::vector<seen>& part) {
    return std::ranges::any_of(part, [&](const seen& p) {
      return p.as.name == s.name && address_of(p.as) == address_of(s);
    });
  }
  // Nobody is told as gone who is there now by the way that is told, unless it goes on in the
  // list by another of its ways (two that turned out to be one).
  void truly_gone(const shown& s) {
    const std::vector<shown> has = there();
    for (const auto& part : model())
      if (is_way(s, part) &&
          std::ranges::none_of(has, [&](const shown& one) { return is_way(one, part); }) &&
          !excuse(part))
        wrong("told as gone, and is there: " + s.name + " " + s.address);
  }
  // A change never goes from a way that is still there to a poorer one of the same device.
  void not_poorer(const shown& old, const shown& s) {
    for (const auto& part : model()) {
      int had = -1, has = -1;
      for (const seen& p : part) {
        if (p.as == old)
          had = p.rank;
        if (p.as == s)
          has = p.rank;
      }
      if (had >= 0 && has > had && !excuse(part))
        wrong("changed to a poorer way: " + s.name + " " + s.address);
    }
  }
  void run(time::duration how_long) {
    const time::instant end = now + how_long;
    std::array<std::byte, 1472> room{};
    for (int turns = 0;; ++turns) {
      if (turns > 200000)
        return wrong("it spins");
      time::instant due = how.slow ? std::max(next_look, now) : book.next_news(now);
      for (const auto& each : at)
        if (each)
          due = std::min(due, book.next_question(*each, now));
      if (!later.empty())
        due = std::min(due, later.begin()->first);
      if (due > end)
        break;
      now = std::max(now, due);
      while (!later.empty() && later.begin()->first <= now) {
        const auto said = later.begin()->second;
        later.erase(later.begin());
        said();
      }
      for (int link = 0; link < links; ++link)
        while (place(link)) {
          const auto question = book.write_question(*place(link), room, now);
          if (question.size == 0)
            break;
          bool ok = false;
          const auto read = mdns::testing::read(std::span(room).first(question.size), ok);
          if (!ok)
            wrong("a question that cannot be read");
          answer(link, question.ipv6, read);
        }
      if (!how.slow) {
        look(false);
      } else if (next_look <= now) {
        look(pick(2) != 0);
        next_look = now + time::milliseconds(pick(6000));
      }
    }
    now = end;
  }

  // ---------------------------------------------------------------- the model

  // Every service of every device on every open link, and which of them are one: those of one name
  // that are at one host, or on one link of one type or at one address.
  parts model() {
    std::vector<seen> all;
    for (const device& d : devices)
      if (d.alive)
        everywhere(d, [&](int link, bool ipv6) {
          const auto i = static_cast<std::size_t>(link);
          if (!place(link) || (!ipv6 && d.four[i] == 0))
            return;
          const int rank = d.four[i] != 0 ? 0 : d.six[i] != 0 ? 1 : 64;
          const io::ipv6_address best = rank == 0
                                            ? io::ipv6_address::mapped(address4(link, d.four[i]))
                                        : rank == 1 ? address6(link, d.six[i])
                                                    : link_local(d.id);
          for (const offer& o : d.offers) {
            const net::service_address address({best, static_cast<std::uint16_t>(o.port)},
                                               static_cast<unsigned>(link + 1));
            std::string type = types[static_cast<std::size_t>(o.type)];
            type.resize(type.size() - 6); // ".local"
            all.push_back(
                {d.id,
                 link,
                 o.type,
                 rank + o.type * 8,
                 {lower(labels[static_cast<std::size_t>(o.label)]), std::string(io::text(address)),
                  type, d.host, std::string(1, static_cast<char>('a' + o.text))}});
          }
        });
    parts out;
    for (seen& first : all) {
      if (first.part != 0)
        continue;
      out.emplace_back();
      first.part = static_cast<int>(out.size());
      for (std::vector<const seen*> open{&first}; !open.empty();) {
        const seen* const a = open.back();
        open.pop_back();
        out.back().push_back(*a);
        for (seen& b : all)
          if (b.part == 0 && b.as.name == a->as.name &&
              (b.as.host == a->as.host ||
               (b.link == a->link &&
                (b.type == a->type || address_of(b.as) == address_of(a->as))))) {
            b.part = first.part;
            open.push_back(&b);
          }
      }
    }
    return out;
  }
  // Whether `s` is this part by its best way.
  static bool fits(const shown& s, const std::vector<seen>& part) {
    const int best = std::ranges::min(part, {}, &seen::rank).rank;
    return std::ranges::any_of(part, [&](const seen& p) { return p.rank == best && p.as == s; });
  }
  std::vector<shown> there() {
    std::vector<shown> out;
    book.each([&](const net::service& one) { out.push_back(shown_of(one)); });
    return out;
  }
  // The program sees each part once, by its best way, or as many as `most`; those it saw before
  // are among them while they are there; and who goes by the news alone knows the same.
  void compare() {
    look(true);
    const parts wanted = model();
    const std::vector<shown> has = there();
    if (has.size() != std::min<std::size_t>(wanted.size(), how.most))
      wrong("there are " + std::to_string(has.size()) + " of " + std::to_string(wanted.size()));
    std::vector<bool> used(wanted.size());
    for (const shown& s : has) {
      std::size_t i = 0;
      while (i < wanted.size() && (used[i] || !fits(s, wanted[i])))
        ++i;
      if (i == wanted.size())
        wrong("nobody is " + s.name + " " + s.address + " " + s.type + " " + s.host + " " + s.text);
      else
        used[i] = true;
    }
    // A service of several devices can have become two: then one of them has the place.
    for (const auto& old : before) {
      bool lives = false, stays = false;
      for (std::size_t i = 0; i < wanted.size(); ++i)
        if (std::ranges::any_of(wanted[i], [&](const seen& p) {
              return std::ranges::any_of(old, [&](const seen& o) { return o.id == p.id; });
            })) {
          lives = true;
          stays = stays || used[i];
        }
      if (lives && !stays && !excuse(old))
        wrong("a newcomer has the place of " + old.front().as.name);
    }
    hit.clear();
    before.clear();
    for (std::size_t i = 0; i < wanted.size(); ++i)
      if (used[i])
        before.push_back(wanted[i]);
    for (const auto& [name, s] : list)
      if (std::ranges::find(has, s) == has.end())
        wrong("the program has an old " + name);
    for (const shown& s : has)
      if (!list.contains(s.name))
        wrong("the program does not have " + s.name);
  }

  // ---------------------------------------------------------------- what happens

  // Whether `me` would not be the second at `its(device)` on a link, as probing sees to (8.1).
  template <class Its>
  bool free(const device& me, Its its) const {
    return std::ranges::none_of(devices, [&](const device& d) {
      if (&d == &me || !d.alive || !its(d))
        return false;
      for (std::size_t i = 0; i < links; ++i)
        if (d.on[i] && me.on[i])
          return true;
      return false;
    });
  }
  bool host_free(const std::string& host, const device& me) const {
    return free(me, [&](const device& d) { return d.host == host; });
  }
  bool name_free(const offer& o, const device& me) const {
    return free(me, [&](const device& d) {
      return std::ranges::any_of(
          d.offers, [&](const offer& p) { return p.label == o.label && p.type == o.type; });
    });
  }
  void arrives() {
    device d;
    d.id = next_id++;
    d.sparse = pick(3) == 0;
    d.host = hosts[static_cast<std::size_t>(pick(4))];
    d.on[static_cast<std::size_t>(pick(links))] = true;
    for (std::size_t i = 0; i < links; ++i) {
      d.on[i] = d.on[i] || pick(2) != 0;
      d.four[i] = pick(4) != 0 ? 10 + d.id % 100 : 0;
      d.six[i] = pick(3) == 0 ? 10 + d.id % 100 : 0;
      d.local[i] = pick(2) != 0 || (d.four[i] == 0 && d.six[i] == 0);
    }
    offer o{pick(4), pick(2), 600 + pick(3), pick(3)};
    if (!host_free(d.host, d) || !name_free(o, d) ||
        std::ranges::count_if(devices, &device::alive) > 5)
      return;
    d.offers.push_back(o);
    o.type = 1 - o.type;
    if (pick(2) != 0 && name_free(o, d))
      d.offers.push_back(o);
    say("STEP " + d.host + " arrives with " + labels[static_cast<std::size_t>(o.label)]);
    devices.push_back(d);
    announce_twice(d);
  }
  // It has other addresses on a link. Gives how long the old ones may still count.
  time::duration moves(device& d) {
    const auto i = static_cast<std::size_t>(pick(links));
    say("STEP " + d.host + " has another address");
    if (pick(3) == 0)
      d.four[i] = d.four[i] != 0 && pick(3) == 0 ? 0 : 110 + pick(40);
    else
      d.six[i] = pick(3) == 0 ? 0 : 110 + pick(40);
    d.local[i] = d.local[i] || (d.four[i] == 0 && d.six[i] == 0);
    announce_twice(d);
    return time::seconds(130);
  }
  void takes_host_name(device& d) {
    const std::string host = hosts[static_cast<std::size_t>(pick(4))];
    if (host == d.host || !host_free(host, d))
      return;
    say("STEP " + d.host + " is " + host + " now");
    everywhere(d, [&](int link, bool ipv6) {
      message m;
      add_addresses(m, d, link, 0);
      send(link, ipv6, m, d.id);
    });
    d.host = host;
    announce_twice(d);
  }
  void offers_less(device& d) {
    if (d.offers.size() < 2)
      return;
    say("STEP " + d.host + " offers one less");
    everywhere(d, [&](int link, bool ipv6) {
      message m;
      add_offer(m, d.offers.back(), d, all_records, true);
      send(link, ipv6, m, d.id);
    });
    d.offers.pop_back();
  }
  time::duration link_changes() {
    const int link = pick(links);
    say("STEP link " + std::to_string(link + 1) + (place(link) ? " goes" : " comes"));
    if (!place(link)) {
      open(link);
      return time::seconds(8);
    }
    book.close(*place(link), now);
    place(link).reset();
    if (pick(2) != 0)
      return time::seconds(12);
    run(time::seconds(3));
    say("STEP and comes back");
    open(link);
    return time::seconds(14);
  }
  // Something happens to a device that is there.
  time::duration happens_to(device& d, int what) {
    if (what < 2) {
      say("STEP " + d.host + (what == 0 ? " says goodbye" : " falls silent"));
      if (what == 0)
        announce(d, true);
      d.alive = false;
      return what == 0 ? time::seconds(6) : time::seconds(130);
    }
    if (what < 4) {
      offer& o = d.offers[static_cast<std::size_t>(pick(static_cast<int>(d.offers.size())))];
      (what == 2 ? o.port : o.text) = what == 2 ? 600 + pick(3) : pick(3);
      say("STEP " + d.host + " has another port or text");
      announce_twice(d);
    } else if (what == 4) {
      return moves(d);
    } else if (what == 5) {
      takes_host_name(d);
    } else {
      offers_less(d);
    }
    return time::seconds(6);
  }
  // One thing happens, and everything about it is said; then the program's list is compared.
  void step() {
    refuse = how.refuses ? 1 + pick(12) : 0;
    time::duration wait = time::seconds(6);
    std::vector<device*> alive;
    for (device& d : devices)
      if (d.alive)
        alive.push_back(&d);
    const int what = alive.size() < 2 ? 0 : pick(13);
    if (what < 3) {
      arrives();
    } else if (what < 10) {
      wait = happens_to(*alive[static_cast<std::size_t>(pick(static_cast<int>(alive.size())))],
                        what - 3);
    } else if (what < 12) {
      wait = link_changes();
    } else {
      say("STEP the computer slept");
      book.slept(now);
      wait = time::seconds(14);
    }
    run(wait);
    refuse = 0;
    if (how.refuses) // what was refused is asked for again a second later
      run(time::seconds(8));
    // Whoever has the place of one that went is asked for its other ways, and is told by its best
    // one no later than `lateness` after it was found. All else is to be right at once.
    if (how.most != mdns::no_limit) {
      look(true);
      if (now < last_find + lateness)
        run(last_find + lateness - now);
    }
    compare();
  }
};

} // namespace neighbors_model
