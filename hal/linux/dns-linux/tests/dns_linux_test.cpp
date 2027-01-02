// dns::system_resolver on files that the test writes and scripted servers on this machine's
// loopback, in a network namespace that the test makes for itself: no question leaves it.
#include "lab.hpp"

#include <fcntl.h>
#include <new>
#include <sys/stat.h>
#include <vtr/testing/panics.hpp>

using namespace dns_linux_testing;
using dns::files_error;
using reply = server_script::reply;

namespace {

// The README names the size; an arm64 Linux may have another.
#if defined(__x86_64__)
static_assert(sizeof(dns::system_resolver) <= 5384);
#endif

// The smallest operator new of this program that there is no memory for (0: none).
std::size_t refused_from = 0;

} // namespace

void* operator new(std::size_t size) {
  if (refused_from == 0 || size < refused_from)
    if (void* const made = std::malloc(size))
      return made;
  throw std::bad_alloc();
}
void operator delete(void* at) noexcept { std::free(at); }
void operator delete(void* at, std::size_t) noexcept { std::free(at); }

namespace {

// A blocking list, whose table takes many steps.
std::string blocking_list(std::string_view last) {
  std::string text;
  for (int i = 0; i < 20'000; ++i)
    text += "0.0.0.0 tracker" + std::to_string(i) + ".example\n";
  return text += last;
}

// Looks for `printer`, `lookups` times at once, and counts the turns that the executor gives
// this task until all have ended.
task<void> all_look(dns::system_resolver& asked, exec::executor& loop, int lookups,
                    std::size_t* turns, int* found) {
  struct one {
    static task<void> look(dns::system_resolver& asked, int* left, int* found) {
      const dns::system_result got = co_await asked.resolve("printer", family::ipv4, seconds(20));
      *found += got.code == status::ok && got.v4(0).value == 0xc0000207 ? 1 : 0;
      --*left;
    }
  };
  int left = lookups;
  for (int i = 0; i < lookups; ++i)
    loop.spawn(one::look(asked, &left, found));
  while (left != 0) {
    ++*turns;
    co_await loop.yield();
  }
}
// The turns that others had while `lookups` waited for a new hosts file.
std::size_t turns_with(lab& t, dns::system_resolver& asked, int lookups) {
  write(t.files.hosts(), blocking_list("192.0.2.7 printer\n"));
  t.clock.by = t.clock.by + seconds(2);
  int found = 0;
  std::size_t turns = 0;
  exec::run(t.loop, all_look(asked, t.loop, lookups, &turns, &found), t.ring);
  CHECK_EQ(found, lookups);
  return turns;
}

// What making a resolver on the lab's files throws: 's' no servers' file, 'h' no hosts' file,
// 'l' too long, 'c' no chance, '-' nothing.
char thrown(lab& t) {
  try {
    dns::system_resolver made(t.ring, t.loop, t.chance, t.paths());
  } catch (const io_failure& e) {
    return e.is(files_error::servers_unreadable) ? 's'
           : e.is(files_error::hosts_unreadable) ? 'h'
           : e.is(files_error::no_chance)        ? 'c'
                                                 : '?';
  } catch (const out_of_space& e) {
    return e.is(files_error::too_large) && e.code() == errc::no_space ? 'l' : '?';
  }
  return '-';
}

} // namespace

TEST_CASE("dns linux: the hosts file, localhost and an address as text need no server, and other "
          "names go to the first one") {
  lab t;
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  CHECK_EQ(t.say(asked, "Printer"), "192.0.2.77");
  CHECK_EQ(t.say(asked, "localhost"), "127.0.0.1");
  CHECK_EQ(t.say(asked, "localhost", family::ipv6), "::1");
  CHECK_EQ(t.say(asked, "192.0.2.1"), "192.0.2.1");
  CHECK_EQ(t.scripts[0].queries, 0u);
  CHECK_EQ(t.say(asked, "www.test"), "192.0.2.10");
  CHECK_EQ(t.say(asked, "nowhere.test"), absent);
  CHECK_EQ(t.scripts[0].queries, 2u);
  CHECK_EQ(t.scripts[1].queries, 0u);
}

TEST_CASE("dns linux: no server hears of a name under .local, of an empty one or of one too long") {
  lab t;
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  CHECK(t.resolve(asked, "grinder.local").code == status::local_name);
  CHECK(t.resolve(asked, "").code == status::bad_name);
  CHECK(t.resolve(asked, std::string(300, 'a')).code == status::bad_name);
  CHECK_EQ(t.scripts[0].queries + t.scripts[1].queries, 0u);
}

TEST_CASE("dns linux: a new hosts file holds from the next lookup, a second after the last look") {
  lab t;
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  t.clock.by = t.clock.by + seconds(2);
  CHECK_EQ(t.say(asked, "printer"), "192.0.2.77"); // looked, and nothing was new
  CHECK_EQ(asked.files_stats().read, 2u);
  write(t.files.hosts(), "192.0.2.7 printer\n");
  CHECK_EQ(t.say(asked, "printer"), "192.0.2.77"); // not looked again yet
  t.clock.by = t.clock.by + seconds(1);
  CHECK_EQ(t.say(asked, "printer"), "192.0.2.7");
  CHECK_EQ(asked.files_stats().read, 3u);
}

TEST_CASE(
    "dns linux: known_here gives what no server is asked for, from the newest hosts file, and "
    "asks nobody") {
  lab t;
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  const auto here = [&](std::string_view name) {
    const auto known = asked.known_here(dns::host_text(name), dns::type_a);
    return !known                      ? std::string("ask")
           : known->code == status::ok ? std::string(io::text(known->v4(0)).c_str())
                                       : std::string(dns::describe(known->code));
  };
  CHECK_EQ(here("printer.office"), "192.0.2.77");
  CHECK_EQ(here("localhost"), "127.0.0.1");
  CHECK_EQ(here("www.test"), "ask");
  CHECK_EQ(here("grinder.local"), dns::describe(status::local_name));
  // One that takes many steps to read is whole at once.
  write(t.files.hosts(), blocking_list("192.0.2.7 www.test\n"));
  t.clock.by = t.clock.by + seconds(2);
  CHECK_EQ(here("www.test"), "192.0.2.7");
  CHECK_EQ(here("printer.office"), "ask");
  CHECK_EQ(t.scripts[0].queries + t.scripts[1].queries, 0u);
}

TEST_CASE("dns linux: a long hosts file is read and gone through in steps, with other work between "
          "them, and by one of the lookups that wait") {
  lab t;
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  // 580 KB in parts of 16 KiB, twice, and 20,000 names, 256 at a time.
  const std::size_t alone = turns_with(t, asked, 1);
  CHECK(alone > 100);
  const std::size_t together = turns_with(t, asked, 50);
  CHECK(together > 100);
  CHECK(together < 2 * alone);
  CHECK_EQ(asked.files_stats().read, 4u);
}

TEST_CASE("dns linux: a lookup that is canceled while a long hosts file is read says so, and the "
          "next one goes on") {
  lab t;
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  write(t.files.hosts(), blocking_list("192.0.2.7 printer\n"));
  t.clock.by = seconds(1);
  io::cancel_source given_up;
  given_up.request_cancel();
  CHECK(t.resolve(asked, "printer", family::ipv4, seconds(20), given_up.token()).code ==
        status::canceled);
  CHECK_EQ(asked.files_stats().read, 2u);
  ::unlink(t.files.hosts().c_str()); // the file that was opened is read to its end
  t.clock.by = seconds(2);
  CHECK_EQ(t.say(asked, "printer"), "192.0.2.7");
  CHECK_EQ(asked.files_stats().read, 3u);
  CHECK_EQ(asked.files_stats().failed, 0u); // nor is another looked for before that
}

TEST_CASE("dns linux: a new hosts file that is too long leaves the old answers, and is counted") {
  lab t;
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  write(t.files.hosts(), std::string(dns::system_resolver::max_file + 1, '#'));
  t.clock.by = seconds(1);
  CHECK_EQ(t.say(asked, "printer"), "192.0.2.77");
  CHECK_EQ(asked.files_stats().failed, 1u);
  CHECK_EQ(asked.files_stats().read, 2u);
}

TEST_CASE("dns linux: a long hosts file that is there from the start, or reloaded, answers the "
          "first lookup") {
  lab t(blocking_list("192.0.2.7 printer\n"));
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  CHECK_EQ(t.say(asked, "printer"), "192.0.2.7");
  CHECK_EQ(t.say(asked, "tracker19999.example"), "0.0.0.0");
  write(t.files.hosts(), blocking_list("192.0.2.8 printer\n"));
  asked.reload();
  CHECK_EQ(t.say(asked, "printer"), "192.0.2.8");
  CHECK_EQ(asked.files_stats().read, 4u);
}

TEST_CASE("dns linux: a long hosts file without memory for its table is searched whole, and one "
          "without memory for its text leaves the old answers, and is counted") {
  lab t(blocking_list("192.0.2.7 printer\n"));
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  const auto said_without = [&](std::size_t from, std::string_view name) {
    refused_from = from;
    const std::string said = t.say(asked, name);
    refused_from = 0;
    return said;
  };
  const std::size_t piece = 4096; // of the table
  CHECK_EQ(said_without(piece, "printer"), "192.0.2.7");
  CHECK_EQ(said_without(piece, "tracker19999.example"), "0.0.0.0");
  CHECK_EQ(asked.files_stats().failed, 0u);

  // A newer file is seen also while the table waits for memory.
  write(t.files.hosts(), blocking_list("192.0.2.8 printer\n"));
  t.clock.by = seconds(2);
  CHECK_EQ(said_without(piece, "printer"), "192.0.2.7");
  CHECK_EQ(asked.files_stats().failed, 1u);
  CHECK_EQ(asked.files_stats().read, 2u);
  t.clock.by = seconds(4);
  CHECK_EQ(t.say(asked, "printer"), "192.0.2.8");
  CHECK_EQ(asked.files_stats().read, 3u);

  write(t.files.hosts(), "192.0.2.9 printer\n");
  t.clock.by = seconds(6);
  CHECK_EQ(said_without(1, "printer"), "192.0.2.8"); // not even for a short text
  CHECK_EQ(asked.files_stats().failed, 2u);
  t.clock.by = seconds(8);
  CHECK_EQ(t.say(asked, "printer"), "192.0.2.9");
  // Now that a short file is in use, there is none for what a file is read with.
  write(t.files.hosts(), "192.0.2.10 printer\n");
  t.clock.by = seconds(10);
  CHECK_EQ(said_without(1, "printer"), "192.0.2.9");
  CHECK_EQ(asked.files_stats().failed, 3u);
}

TEST_CASE("dns linux: a hosts file of the same size and time is seen to be another") {
  lab t("192.0.2.77 printer\n");
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  struct ::stat before{};
  REQUIRE(::stat(t.files.hosts().c_str(), &before) == 0);
  write(t.files.hosts(), "192.0.2.78 printer\n");
  const ::timespec times[2] = {before.st_atim, before.st_mtim};
  REQUIRE(::utimensat(AT_FDCWD, t.files.hosts().c_str(), times, 0) == 0);
  t.clock.by = seconds(1);
  CHECK_EQ(t.say(asked, "printer"), "192.0.2.78");
}

TEST_CASE("dns linux: new servers are asked, and what the old ones said is forgotten; the same "
          "servers in a new file change nothing") {
  lab t;
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  CHECK_EQ(t.say(asked, "www.test"), "192.0.2.10");
  write(t.files.servers(), "# as before\nnameserver 127.0.0.1\nnameserver 127.0.0.2\n");
  t.clock.by = seconds(1);
  CHECK(t.resolve(asked, "www.test").from_cache);
  write(t.files.servers(), "nameserver 127.0.0.2\n");
  t.clock.by = seconds(2);
  CHECK_EQ(t.say(asked, "www.test"), "192.0.2.11");
  REQUIRE(asked.servers().size() == 1);
  CHECK(asked.servers()[0].address() == io::ipv6_address::mapped(second_address));
  CHECK_EQ(asked.files_stats().read, 4u);
}

TEST_CASE("dns linux: a file that is gone or cannot be read leaves the old answers, and is "
          "counted") {
  lab t;
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  ::unlink(t.files.hosts().c_str());
  t.clock.by = seconds(1);
  CHECK_EQ(t.say(asked, "printer"), "192.0.2.77");
  CHECK_EQ(asked.files_stats().failed, 1u);
  REQUIRE(::mkdir(t.files.hosts().c_str(), 0700) == 0); // a folder in its place
  t.clock.by = seconds(2);
  CHECK_EQ(t.say(asked, "printer"), "192.0.2.77");
  CHECK_EQ(asked.files_stats().failed, 2u);
  ::rmdir(t.files.hosts().c_str());
  write(t.files.hosts(), "192.0.2.7 printer\n");
  t.clock.by = seconds(3);
  CHECK_EQ(t.say(asked, "printer"), "192.0.2.7");
  CHECK_EQ(asked.files_stats().failed, 2u);
}

TEST_CASE("dns linux: reload reads at once, takes a file that is gone for an empty one, and "
          "throws for one that cannot be read, with the old answers left") {
  lab t;
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  write(t.files.hosts(), "192.0.2.7 printer\n");
  asked.reload();
  CHECK_EQ(t.say(asked, "printer"), "192.0.2.7");
  write(t.files.servers(), "nameserver 127.0.0.2\n");
  ::unlink(t.files.hosts().c_str());
  REQUIRE(::mkdir(t.files.hosts().c_str(), 0700) == 0);
  bool refused = false;
  try {
    asked.reload();
  } catch (const io_failure& e) {
    refused = e.is(files_error::hosts_unreadable);
  }
  CHECK(refused);
  CHECK_EQ(asked.servers().size(), 2u); // neither file is taken
  CHECK_EQ(t.say(asked, "printer"), "192.0.2.7");
  ::rmdir(t.files.hosts().c_str());
  asked.reload();
  CHECK_EQ(asked.servers().size(), 1u);
  CHECK_EQ(t.say(asked, "printer"), absent);
}

TEST_CASE("dns linux: without a nameserver line the server is this machine, and with none that "
          "can be asked there is none") {
  for (const char* text : {"", "search office\n# nameserver 127.0.0.2\n"}) {
    lab t("", text);
    dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
    CHECK_EQ(t.say(asked, "www.test"), "192.0.2.10");
  }
  lab t("", "nameserver fe80::1%eth0\n");
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  CHECK(t.resolve(asked, "www.test").code == status::no_servers);
}

TEST_CASE("dns linux: files that do not exist are empty ones, and one that is there and cannot be "
          "read is an exception") {
  {
    lab t;
    ::unlink(t.files.servers().c_str());
    ::unlink(t.files.hosts().c_str());
    CHECK_EQ(thrown(t), '-');
    REQUIRE(::mkdir(t.files.hosts().c_str(), 0700) == 0);
    CHECK_EQ(thrown(t), 'h');
    REQUIRE(::mkdir(t.files.servers().c_str(), 0700) == 0);
    CHECK_EQ(thrown(t), 's');
  }
  lab t;
  t.chance.works = false;
  CHECK_EQ(thrown(t), 'c');
}

TEST_CASE("dns linux: a hosts file of 8 MiB is read, and one of a byte more is refused") {
  const std::string last = "\n192.0.2.9 last\n";
  std::string text(dns::system_resolver::max_file - last.size(), '#');
  lab t(text + last);
  {
    dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
    CHECK_EQ(t.say(asked, "last"), "192.0.2.9");
  }
  write(t.files.hosts(), text + "#" + last);
  CHECK_EQ(thrown(t), 'l');
}

TEST_CASE("dns linux: a dead first server costs two lookups its two seconds, and the next none") {
  lab t;
  t.scripts[0].mode = reply::silent;
  t.scripts[1].hosts[1] = {"a.test", io::ipv4_address{0xc000020b}, 300};
  t.scripts[1].hosts[2] = {"b.test", io::ipv4_address{0xc000020b}, 300};
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  CHECK_EQ(t.say(asked, "www.test"), "192.0.2.11");
  CHECK(t.took >= seconds(2));
  CHECK_EQ(t.say(asked, "a.test"), "192.0.2.11");
  CHECK(t.took >= seconds(2));
  CHECK_EQ(t.say(asked, "b.test"), "192.0.2.11");
  CHECK(t.took < seconds(2));
  CHECK_EQ(t.scripts[0].queries, 2u);
}

TEST_CASE("dns linux: a limit ends a lookup as timed_out, and the program's token as canceled") {
  lab t;
  t.scripts[0].mode = reply::silent;
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  CHECK(t.resolve(asked, "www.test", family::ipv4, milliseconds(50)).code == status::timed_out);
  CHECK(t.took >= milliseconds(50));
  CHECK(t.took < seconds(2));
  io::cancel_source given_up;
  given_up.request_cancel();
  CHECK(t.resolve(asked, "www.test", family::ipv4, seconds(9), given_up.token()).code ==
        status::canceled);
}

namespace {

// Answers one question over TCP, as `script` says, and closes.
task<void> answer_over_tcp(uring::ring& ring, const server_script& script, unsigned* answered,
                           io::cancel_token stop) {
  auto listener = uring::legacy::listen(ring, io::ipv4_endpoint{first_address, dns::server_port});
  REQUIRE(listener);
  auto stream = co_await listener->accept(stop);
  REQUIRE(stream);
  fixed_buffer_pool<2048, 2> buffers;
  lease question = buffers.try_acquire();
  while (question.bytes().size() < 2 ||
         question.bytes().size() < 2u + load_be16(question.bytes().data())) {
    auto got = co_await stream->read(std::move(question), stop);
    REQUIRE(got.status && *got.status != 0);
    question = std::move(got.buffer);
  }
  dns::reader from(question.bytes().subspan(2));
  const auto head = from.read_header();
  dns::reader::question asked;
  REQUIRE(head && from.read_question(asked));
  fixed_buffer_pool<4096, 1> large;
  lease out = large.try_acquire();
  // With 3,000 bytes behind the answer: over TCP a message is as long as the server likes.
  const std::size_t size =
      dns::testing::build_reply(script, head->id, asked, out.spare().subspan(2)) + 3000;
  std::ranges::fill(out.spare().subspan(size + 2 - 3000, 3000), std::byte{0});
  store_be16(out.spare().data(), static_cast<std::uint16_t>(size));
  out.commit(static_cast<std::uint32_t>(size + 2));
  (void)co_await stream->write(std::move(out), stop);
  ++*answered;
}

} // namespace

TEST_CASE("dns linux: an answer that is cut short over UDP is asked for again over TCP, where one "
          "of three kilobytes has room") {
  lab t;
  t.scripts[0].mode = reply::truncated;
  server_script whole = t.scripts[1];
  unsigned answered = 0;
  t.loop.spawn(answer_over_tcp(t.ring, whole, &answered, t.stop.token()));
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  CHECK_EQ(t.say(asked, "www.test"), "192.0.2.11");
  CHECK_EQ(answered, 1u);
  CHECK_EQ(t.scripts[1].queries, 0u);
}

TEST_CASE("dns linux: dns::connector connects to a name of the hosts file") {
  lab t("127.0.0.1 door\n");
  auto listener = uring::legacy::listen(t.ring, io::ipv4_endpoint{first_address, 0});
  REQUIRE(listener);
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  uring::legacy::tcp6_stream_source streams{uring::tcp6_stream_source{&t.ring}};
  dns::connector connector(asked, streams, t.loop);
  std::optional<dns::connect_status> ended;
  const std::uint16_t port = listener->local_endpoint().port();
  exec::run(t.loop, connect_to(connector, "door", port, &ended), t.ring);
  CHECK(ended == dns::connect_status::connected);
  exec::run(t.loop, connect_to(connector, "grinder.local", 80, &ended), t.ring);
  CHECK(ended == dns::connect_status::local_name);
  CHECK_EQ(t.scripts[0].queries, 0u);
}

TEST_CASE("dns linux: a record type that is no address is bad_name") {
  lab t;
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  std::optional<dns::result> found;
  exec::run(
      t.loop,
      [](dns::system_resolver& asking, std::optional<dns::result>* out) -> task<void> {
        *out = co_await asking.resolve("printer", dns::type_ptr, {});
      }(asked, &found),
      t.ring);
  CHECK(found->code == status::bad_name);
}

TEST_CASE("dns linux: a resolver that goes before its lookup panics") {
  const auto too_soon = [](void*) {
    lab here; // the child's own: the kernel takes entries for a ring only from who made it
    here.scripts[0].mode = reply::silent;
    std::optional<dns::system_resolver> asked;
    asked.emplace(here.ring, here.loop, here.chance, here.paths());
    std::optional<dns::system_result> found;
    here.loop.spawn(lab::look(*asked, "www.test", family::ipv4, seconds(9), {}, &found));
    (void)here.loop.run_ready(8);
    asked.reset();
  };
  const auto end = testing::run_in_child(too_soon, nullptr, true);
  CHECK(end.how == testing::child_end::kind::aborted);
  CHECK(end.text.contains("lookups_ == 0"));
}
