// The bodies of rooms.hpp's functions. Their declarations and contracts are in
// `../rooms.hpp`, which includes this file at its end; included first, it includes
// rooms.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/http/testing/rooms.hpp> // IWYU pragma: keep

namespace vtr::http::testing {

inline char rooms_file_byte(std::uint64_t at) {
  return static_cast<char>('a' + (at / 7 + at / 4093) % 26);
}

template <io::timer_service Timers>
template <class Body, room_stream Out>
vtr::task<void> rooms_site<Timers>::stream(const request_head& head, Body&, Out& out) {
  ++running;
  const counted here{&running};
  const std::string_view path = head.target;
  if (path == "/sketch")
    co_await sketch(out);
  else if (path == "/lines")
    co_await lines(out, 0, line_count);
  else if (path == "/file" || path == "/hole")
    co_await file(out, path == "/hole");
  else if (path == "/mixed")
    co_await mixed(out);
  else if (path == "/two")
    co_await vtr::when_all(tagged(out, 'a'), tagged(out, 'b'));
  else if (path == "/over" || path == "/under")
    co_await declared(out, path == "/over" ? 6 : 10);
  else if (path == "/small")
    co_await small(out);
  else if (path == "/late")
    co_await late(out);
  else if (path == "/kept" || path == "/leased")
    co_await keep(out, path == "/leased");
  else if (path == "/pauses")
    co_await pauses(out);
  else if (path == "/throws" || path == "/throws-late")
    co_await throws(out, path == "/throws-late");
  else if (path == "/endless")
    co_await vtr::when_all(reads(out), endless(out), endless(out));
  else
    out.status = 404;
}

template <io::timer_service Timers>
void rooms_site<Timers>::fill(slice& into, std::string_view text) {
  std::memcpy(into.bytes().data(), text.data(), text.size());
}

template <io::timer_service Timers>
slice rooms_site<Timers>::filled(room& of, std::size_t at, std::string_view text) {
  slice piece = of.slice(at, text.size());
  fill(piece, text);
  return piece;
}

template <io::timer_service Timers>
vtr::task<void> rooms_site<Timers>::pause(int milliseconds) {
  co_await io::pause_until(*timers_, timers_->now() + time::milliseconds(milliseconds), {});
}

template <io::timer_service Timers>
template <class Out>
vtr::task<void> rooms_site<Timers>::sketch(Out& out) {
  auto buf = co_await out.send_room();
  if (!buf)
    co_return;
  out.write(filled(buf, 6, "first "), io::more);
  out.write(filled(buf, 0, "second"), io::flush);
  buf.consume(12);
}

template <io::timer_service Timers>
template <class Out>
vtr::task<void> rooms_site<Timers>::lines(Out& out, int from, int to) {
  room buf;
  for (int i = from; i < to; ++i) {
    if (buf.size() < 32 && !(buf = co_await out.send_room()))
      co_return;
    slice line = buf.slice(0, 32);
    const int n = std::snprintf(reinterpret_cast<char*>(line.bytes().data()), 32, "line %d\n", i);
    const auto size = static_cast<std::size_t>(n);
    out.write(std::move(line).first(size), io::write);
    buf.consume(size);
  }
}

template <io::timer_service Timers>
vtr::task<vtr::lease> rooms_site<Timers>::read(std::uint64_t at, std::size_t count,
                                               int milliseconds, vtr::lease into) {
  co_await pause(milliseconds);
  for (std::size_t i = 0; i < count; ++i)
    into.spare()[i] = static_cast<std::byte>(rooms_file_byte(at + i));
  into.commit(static_cast<std::uint32_t>(count));
  co_return into;
}

template <io::timer_service Timers>
template <class Out>
void rooms_site<Timers>::in_order<Out>::done(std::size_t i, slice&& part, std::size_t wanted,
                                             std::size_t got) {
  if (got != wanted)
    return out.abort();
  there[i] = std::move(part).first(got);
  for (; next < there.size() && there[next]; ++next)
    out.write(std::move(*there[next]));
}

template <io::timer_service Timers>
template <class Out>
vtr::task<void> rooms_site<Timers>::part(in_order<Out>& to, std::size_t i, slice into,
                                         std::uint64_t at, bool cut) {
  const auto wanted = static_cast<std::size_t>(
      std::min<std::uint64_t>(into.size(), file_size - std::min(at, file_size)));
  // The last part comes first, the first in the middle.
  constexpr int takes[] = {2, 3, 1};
  const vtr::lease got = co_await read(at, cut ? wanted / 2 : wanted, takes[i], into.lease());
  to.done(i, std::move(into), wanted, got.size());
}

template <io::timer_service Timers>
template <class Out>
vtr::task<void> rooms_site<Timers>::file(Out& out, bool hole) {
  for (std::uint64_t at = 0; at < file_size;) {
    auto buf = co_await out.send_room();
    if (!buf)
      co_return;
    const std::size_t size = buf.size() / 3;
    in_order<Out> parts{out};
    co_await vtr::when_all(part(parts, 0, buf.slice(0, size), at, false),
                           part(parts, 1, buf.slice(size, size), at + size, hole && at > 30'000),
                           part(parts, 2, buf.slice(2 * size, size), at + 2 * size, false));
    at += 3 * size;
  }
}

template <io::timer_service Timers>
template <class Out>
vtr::task<void> rooms_site<Timers>::mixed(Out& out) {
  constexpr io::write_level levels[] = {io::more, io::write, io::flush};
  room buf;
  for (int i = 0; i < 1000; ++i) {
    const std::string number = std::to_string(i);
    if (!co_await out.write(number + "t", levels[i % 3]))
      co_return;
    if (buf.size() < 8 && !(buf = co_await out.send_room()))
      co_return;
    out.write(filled(buf, 0, number + "s"), levels[i / 3 % 3]);
    buf.consume(number.size() + 1);
    if (i % 100 == 0 && !co_await out.flush())
      co_return;
  }
}

template <io::timer_service Timers>
template <class Out>
vtr::task<void> rooms_site<Timers>::tagged(Out& out, char tag) {
  room buf;
  for (int i = 0; i < 2000; ++i) {
    if (buf.size() < 32 && !(buf = co_await out.send_room()))
      co_return;
    slice line = buf.slice(0, 32);
    const int n = std::snprintf(reinterpret_cast<char*>(line.bytes().data()), 32, "%c%d\n", tag, i);
    out.write(std::move(line).first(static_cast<std::size_t>(n)));
    buf.consume(static_cast<std::size_t>(n));
    if (i % 50 == 0)
      co_await pause(1);
  }
}

template <io::timer_service Timers>
template <class Out>
vtr::task<void> rooms_site<Timers>::declared(Out& out, std::uint64_t length) {
  out.content_length = length;
  auto buf = co_await out.send_room();
  if (!buf)
    co_return;
  out.write(filled(buf, 0, "abcd"));
  judge(!out.write(filled(buf, 4, "efgh"), io::write), length < 8);
}

template <io::timer_service Timers>
template <class Out>
vtr::task<void> rooms_site<Timers>::small(Out& out) {
  out.status = 404;
  auto buf = co_await out.send_room();
  if (!buf)
    co_return;
  slice never = filled(buf, 100, "this slice is dropped");
  out.write(filled(buf, 0, "nothing here"));
}

template <io::timer_service Timers>
template <class Out>
vtr::task<void> rooms_site<Timers>::late(Out& out) {
  auto buf = co_await out.send_room();
  if (!buf)
    co_return;
  out.write(filled(buf, 0, "abcd"));
  slice more = filled(buf, 4, "efgh");
  judge(co_await out.finish(), true);
  judge(!out.write(std::move(more), io::flush), true);
  const room after = co_await out.send_room();
  judge(!after, true);
}

template <io::timer_service Timers>
template <class Out>
vtr::task<void> rooms_site<Timers>::keep(Out& out, bool leased) {
  kept_room = co_await out.send_room();
  if (!kept_room)
    co_return;
  out.write(filled(kept_room, 0, "abcd"), io::write);
  kept = filled(kept_room, 4, "efgh");
  if (leased)
    kept_lease = kept->lease();
}

template <io::timer_service Timers>
template <class Out>
vtr::task<void> rooms_site<Timers>::pauses(Out& out) {
  for (int i = 0; i < 5; ++i) {
    auto buf = co_await out.send_room(); // after the event that it is for
    if (!buf)
      co_return;
    out.write(filled(buf, 0, "tick "), io::flush);
    buf = {};
    co_await pause(3);
  }
}

template <io::timer_service Timers>
template <class Out>
vtr::task<void> rooms_site<Timers>::throws(Out& out, bool after_the_head) {
  auto buf = co_await out.send_room();
  if (!buf)
    co_return;
  out.write(filled(buf, 0, "not to be seen as whole"));
  if (after_the_head)
    (void)co_await out.flush();
  vtr::raise<vtr::io_failure>(vtr::errc::io_failure);
}

template <io::timer_service Timers>
template <class Out>
vtr::task<void> rooms_site<Timers>::reads(Out& out) {
  auto buf = co_await out.send_room();
  if (!buf)
    co_return;
  slice into = buf.slice(0, 1000);
  buf = {};
  (void)co_await read(0, 1000, 200, into.lease()); // it ends long after the client has gone
  judge(!out.write(std::move(into)), true);
}

template <io::timer_service Timers>
template <class Out>
vtr::task<void> rooms_site<Timers>::endless(Out& out) {
  std::optional<slice> last;
  for (;;) {
    auto buf = co_await out.send_room();
    if (!buf)
      break;
    const std::string text(buf.size() - 1, 'x');
    out.write(filled(buf, 0, text));
    last = filled(buf, text.size(), "y");
  }
  judge(last && !out.write(std::move(*last)), true);
}

template <io::timer_service Timers>
void rooms_site<Timers>::judge(bool refused, bool must) {
  if (refused != must)
    ++wrong;
  else if (refused)
    ++refusals;
}

} // namespace vtr::http::testing

namespace vtr::http::testing {

namespace rooms_cases {

template <class Client, class Site>
vtr::task<void> order(Client& client, Site&, io::testing::report& results) {
  const rooms_answer sketch = co_await client.ask("GET", "/sketch");
  VTR_CONTRACT(results, sketch.whole && sketch.status == 200);
  VTR_CONTRACT(results, sketch.body == "first second");
  const rooms_answer pauses = co_await client.ask("GET", "/pauses");
  VTR_CONTRACT(results, pauses.whole && pauses.body == "tick tick tick tick tick ");
  VTR_CONTRACT(results, co_await client.settled(0));
}

template <class Client, class Site>
vtr::task<void> many(Client& client, Site&, io::testing::report& results) {
  std::string want;
  for (int i = 0; i < Site::line_count; ++i)
    want += "line " + std::to_string(i) + "\n";
  VTR_CONTRACT(results, want.size() > std::size_t{8} * 4096); // more than may be on its way
  const rooms_answer lines = co_await client.ask("GET", "/lines");
  VTR_CONTRACT(results, lines.whole && lines.body == want);
  VTR_CONTRACT(results, co_await client.settled(0));
}

template <class Client, class Site>
vtr::task<void> file(Client& client, Site&, io::testing::report& results) {
  std::string want;
  for (std::uint64_t i = 0; i < Site::file_size; ++i)
    want += rooms_file_byte(i);
  const rooms_answer all = co_await client.ask("GET", "/file");
  VTR_CONTRACT(results, all.whole && all.body == want);
  const rooms_answer hole = co_await client.ask("GET", "/hole");
  VTR_CONTRACT(results, !hole.whole);
  VTR_CONTRACT(results, want.starts_with(hole.body));
  VTR_CONTRACT(results, co_await client.settled(0));
}

template <class Client, class Site>
vtr::task<void> mixed(Client& client, Site&, io::testing::report& results) {
  std::string want;
  for (int i = 0; i < 1000; ++i)
    want += std::to_string(i) + "t" + std::to_string(i) + "s";
  const rooms_answer all = co_await client.ask("GET", "/mixed");
  VTR_CONTRACT(results, all.whole && all.body == want);
  VTR_CONTRACT(results, co_await client.settled(0));
}

template <class Client, class Site>
vtr::task<void> two_writers(Client& client, Site&, io::testing::report& results) {
  const rooms_answer both = co_await client.ask("GET", "/two");
  VTR_CONTRACT(results, both.whole);
  int next[2] = {}, turns = 0;
  char before = 0;
  std::string_view rest = both.body;
  while (!rest.empty()) {
    const std::size_t end = rest.find('\n');
    VTR_CONTRACT(results, end != std::string_view::npos);
    const char tag = rest[0];
    VTR_CONTRACT(results, tag == 'a' || tag == 'b');
    VTR_CONTRACT(results, rest.substr(1, end - 1) == std::to_string(next[tag - 'a']++));
    turns += tag != before ? 1 : 0;
    before = tag;
    rest.remove_prefix(end + 1);
  }
  VTR_CONTRACT(results, next[0] == 2000 && next[1] == 2000);
  VTR_CONTRACT(results, turns > 10); // they did write by turns
  VTR_CONTRACT(results, co_await client.settled(0));
}

template <class Client, class Site>
vtr::task<void> lengths(Client& client, Site& site, io::testing::report& results) {
  const rooms_answer small = co_await client.ask("GET", "/small");
  VTR_CONTRACT(results, small.whole && small.status == 404);
  VTR_CONTRACT(results, small.body == "nothing here" && small.length == "12");
  const rooms_answer head = co_await client.ask("HEAD", "/lines");
  VTR_CONTRACT(results, head.whole && head.status == 200 && head.body.empty());
  site.refusals = 0;
  const rooms_answer over = co_await client.ask("GET", "/over");
  VTR_CONTRACT(results, !over.whole);
  VTR_CONTRACT(results, site.refusals == 1);
  const rooms_answer under = co_await client.ask("GET", "/under");
  VTR_CONTRACT(results, !under.whole);
  VTR_CONTRACT(results, site.wrong == 0);
  VTR_CONTRACT(results, co_await client.settled(0));
}

template <class Client, class Site>
vtr::task<void> past_the_end(Client& client, Site& site, io::testing::report& results) {
  site.refusals = 0;
  const rooms_answer late = co_await client.ask("GET", "/late");
  VTR_CONTRACT(results, late.whole && late.body == "abcd");
  VTR_CONTRACT(results, co_await client.settled(0)); // the handler goes on after its finish()
  VTR_CONTRACT(results, site.refusals == 3 && site.wrong == 0);
  const rooms_answer kept = co_await client.ask("GET", "/kept");
  VTR_CONTRACT(results, kept.whole && kept.body == "abcd");
  VTR_CONTRACT(results, co_await client.settled(1)); // the site has its room and a slice
  VTR_CONTRACT(results, site.kept_room.slice(4, 4).size() == 4);
  site.kept_room = {};
  site.kept.reset();
  VTR_CONTRACT(results, co_await client.settled(0));
  const rooms_answer leased = co_await client.ask("GET", "/leased"); // a read is under way
  VTR_CONTRACT(results, !leased.whole);
  site.kept_room = {};
  site.kept.reset();
  VTR_CONTRACT(results, co_await client.settled(1));
  site.kept_lease.reset();
  VTR_CONTRACT(results, co_await client.settled(0));
}

template <class Client, class Site>
vtr::task<void> failures(Client& client, Site&, io::testing::report& results) {
  const rooms_answer before = co_await client.ask("GET", "/throws");
  VTR_CONTRACT(results, before.whole && before.status == 500);
  VTR_CONTRACT(results, before.body.find("not to be seen") == std::string::npos);
  const rooms_answer after = co_await client.ask("GET", "/throws-late");
  VTR_CONTRACT(results, after.status == 200 && !after.whole);
  VTR_CONTRACT(results, co_await client.settled(0));
}

template <class Client, class Site>
vtr::task<void> client_leaves(Client& client, Site& site, io::testing::report& results) {
  site.refusals = 0;
  co_await client.leave("/endless");
  VTR_CONTRACT(results, co_await client.settled(0));
  VTR_CONTRACT(results, site.refusals == 3 && site.wrong == 0);
}

} // namespace rooms_cases

} // namespace vtr::http::testing

namespace vtr::http::testing {

template <class Client, class Site>
vtr::task<void> run_rooms_suite(Client& client, Site& site, io::testing::report& results) {
  struct one {
    const char* name;
    vtr::task<void> (*run)(Client&, Site&, io::testing::report&);
  };
  constexpr one all[] = {
      {"the writes make the order", &rooms_cases::order<Client, Site>},
      {"more lines than may be on their way", &rooms_cases::many<Client, Site>},
      {"a file's parts read at once, and one with a hole", &rooms_cases::file<Client, Site>},
      {"text and slices in one order", &rooms_cases::mixed<Client, Site>},
      {"two writers", &rooms_cases::two_writers<Client, Site>},
      {"a small answer, HEAD, and a declared length", &rooms_cases::lengths<Client, Site>},
      {"past the response's end", &rooms_cases::past_the_end<Client, Site>},
      {"a handler that throws", &rooms_cases::failures<Client, Site>},
      {"a client that leaves", &rooms_cases::client_leaves<Client, Site>},
  };
  for (const one& each : all) {
    results.suite_case = each.name;
    co_await each.run(client, site, results);
    if (!results.ok())
      co_return;
  }
}

} // namespace vtr::http::testing
