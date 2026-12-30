// What the servers of several cores say and count as one (vtr/web/detail/many_cores.hpp), step by
// step on one thread. Whole servers on several cores: web_server_cores_test.cpp.
#include <array>
#include <atomic>
#include <list>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/testing/expect_failure.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/detail/many_cores.hpp>

namespace {

using namespace vtr;
using namespace vtr::literals;
using net::testing::made_up_network;
using web::detail::core_of_server;
using web::detail::made_once;
using web::detail::server_of_all;

using lines = std::vector<std::string>;

// The servers of three cores, and what they said.
struct three {
  lines said;
  server_of_all all{3};
  std::list<std::optional<core_of_server>> cores;
  core_of_server& first = comes();
  core_of_server& second = comes();
  core_of_server& third = comes();

  core_of_server& comes() {
    return cores.emplace_back().emplace(
        all, web::detail::teller{this, [](void* to, std::string_view text) noexcept {
                                   static_cast<three*>(to)->said.emplace_back(text);
                                 }});
  }
  void leaves(core_of_server& one) {
    for (auto& each : cores)
      if (each && &*each == &one)
        each.reset();
  }
};
web::detail::line text(std::string_view of) {
  web::detail::line out;
  out << of;
  return out;
}
const time::instant start = time::instant{} + time::hours(5);

} // namespace

TEST_CASE("servers together: the last that is ready says that all serve") {
  three it;
  CHECK(it.first.leads());
  CHECK(!it.second.leads());
  const auto where = text("serving on http://here/");
  CHECK(it.second.ready(where)); // the first waits for the others
  CHECK(!it.first.ready(where));
  CHECK(it.said.empty());
  CHECK(!it.third.ready(where));
  it.second.late(where);
  CHECK(it.said == lines{"serving on http://here/, on 3 cores"});
}

TEST_CASE("servers together: a core that comes late is not waited for, and told when it is there") {
  three it;
  const auto where = text("serving on http://here/");
  CHECK(it.first.ready(where));
  CHECK(!it.second.ready(where));
  it.first.late(where);
  CHECK(!it.third.ready(where));
  CHECK(it.said ==
        lines{"serving on http://here/, on 2 of 3 cores", "serving on http://here/, on 3 cores"});
}

TEST_CASE("servers together: an address that comes later is told once, when the cores are there") {
  three it;
  const auto where = text("serving on http://here/");
  CHECK(it.first.ready({})); // not known yet
  CHECK(!it.second.ready({}));
  CHECK(!it.first.moved(where)); // the third one may still come
  it.first.late({});
  CHECK(it.said.empty());
  CHECK(it.second.moved(where));
  CHECK(it.said.empty()); // the first tells it for all
  CHECK(it.first.moved(where));
  CHECK(!it.third.ready({}));
  CHECK(it.first.moved(text("serving on http://there/")));
  CHECK(it.said ==
        lines{"serving on http://here/, on 2 of 3 cores", "serving on http://there/, on 3 cores"});
}

TEST_CASE("servers together: a server stops with its own stop, and with that of all") {
  io::cancel_source own, of_all;
  {
    web::detail::stop_with_all with_own(own.token(), of_all.token());
    CHECK(!with_own.token().requested());
    own.request_cancel();
    CHECK(with_own.token().requested());
  }
  web::detail::stop_with_all with_all({}, of_all.token());
  CHECK(!with_all.token().requested());
  of_all.request_cancel();
  CHECK(with_all.token().requested());
  web::detail::stop_with_all late({}, of_all.token());
  CHECK(late.token().requested());
}

TEST_CASE("servers together: the end is told once, with the sum of all") {
  three it;
  it.first.ending(1, 0, false);
  it.second.ending(1, 1, true);
  CHECK(it.said.empty());
  it.third.ending(0, 0, false);
  it.first.waiting(1);
  it.second.waiting(1);
  it.third.waiting(0);
  CHECK(it.said == lines{"ending: 2 requests still get their answer, and 1 is still being sent "
                         "(Ctrl-C again ends at once)",
                         "still waiting: 2 handlers go on after their requests were stopped"});
}

TEST_CASE("servers together: a line says once that one ended and that others go on") {
  three it;
  it.first.ends_alone({});
  it.first.ending(0, 0, false);
  CHECK(it.said == lines{"the program ended its server on one core, and others may still serve: "
                         "net.core().end_all() ends it on all"});
  it.second.ends_alone({});
  it.second.ending(0, 0, false);
  CHECK_EQ(it.said.size(), 1U);
}

TEST_CASE("servers together: the end of the core with the name is told, whoever ended before") {
  three it;
  it.first.ends_alone({});
  it.first.ending(0, 0, false);
  it.second.ends_alone("lamp");
  REQUIRE(it.said.size() == 2);
  CHECK_EQ(it.said[1], "the program ended its server on one core, and others may still serve, but "
                       "the name lamp.local is no longer answered: net.core().end_all() ends it on "
                       "all");
}

TEST_CASE("servers together: no line says that the last one ended alone") {
  three it;
  it.first.ending(0, 0, false);
  it.second.ending(0, 0, false);
  it.third.ends_alone("lamp");
  CHECK(it.said.empty());
}

TEST_CASE("servers together: who has left is not waited for, and in no sum") {
  three it;
  it.first.ending(5, 0, false);
  it.second.ending(2, 0, false);
  it.leaves(it.first); // its five have ended
  CHECK(it.said.empty());
  it.leaves(it.third); // it never came to its end
  CHECK(it.said == lines{"ending: 2 requests still get their answer"});
  it.second.waiting(0);
  it.leaves(it.second);
  CHECK_EQ(it.said.size(), 1U);
}

TEST_CASE("servers together: a core that is late for the end does not have it told again") {
  three it;
  for (core_of_server* const each : {&it.first, &it.second, &it.third})
    each->ending(1, 0, false);
  core_of_server& late = it.comes();
  late.ending(0, 0, false);
  CHECK(it.said == lines{"ending: 3 requests still get their answer"});
}

TEST_CASE("servers together: a server that is opened again has an end of its own") {
  three it;
  for (core_of_server* const each : {&it.second, &it.third})
    it.leaves(*each);
  it.first.ending(1, 0, false);
  it.leaves(it.first);
  core_of_server& again = it.comes();
  CHECK(again.leads());
  again.ending(1, 0, false);
  CHECK_EQ(it.said.size(), 2U);
}

TEST_CASE("servers together: failed handlers get one line a second, wherever they were") {
  three it;
  const std::runtime_error no("no lamp");
  CHECK(!it.first.failed("GET", "/a", &no, start));
  const auto until = it.second.failed("GET", "/b", &no, start + 300_ms);
  REQUIRE(until.has_value());
  CHECK(*until == start + 1_s);
  CHECK(!it.third.failed("GET", "/c", &no, start + 400_ms)); // b tells it
  CHECK_EQ(it.said.size(), 1U);
  it.second.failed_later(*until);
  CHECK(it.said == lines{"GET /a failed: no lamp", "GET /c failed (and 1 more before): no lamp"});
  CHECK(it.first.failed("GET", "/a", &no, *until + 999_ms).has_value());
  it.first.cannot_wait();
  it.leaves(it.first); // nobody else would
  CHECK(it.said.back() == "GET /a failed: no lamp");
  CHECK_EQ(it.said.size(), 3U);
}

TEST_CASE("servers together: the lines of a full machine and of foreign names come once for all") {
  three it;
  CHECK(!it.first.tells_full(true, start)); // the cores still start, and one may fail for that
  (void)it.first.ready(text("here"));
  CHECK(!it.first.tells_full(true, start));
  it.first.late(text("here"));
  CHECK(it.first.tells_full(true, start));
  CHECK(!it.second.tells_full(true, start + 59_min));
  CHECK(it.second.tells_full(false, start)); // for another reason
  CHECK(it.third.tells_full(true, start + 60_min));
  CHECK(it.first.tells_name(start, 60_s));
  CHECK(!it.second.tells_name(start + 59_s, 60_s));
  CHECK(it.second.tells_name(start + 60_s, 60_s));
}

TEST_CASE("servers together: one limit on the requests of all") {
  server_of_all all(2);
  CHECK(all.takes_place(2));
  CHECK(all.takes_place(2));
  CHECK(!all.takes_place(2));
  all.gives_place();
  CHECK(all.takes_place(2));
  CHECK(!all.takes_place(2)); // the refused ones left nothing behind
}

TEST_CASE("servers together: the limit holds for threads that ask at the same time") {
  constexpr unsigned most = 2;
  server_of_all all(4);
  std::atomic<unsigned> inside = 0;
  std::atomic<unsigned> too_many = 0;
  {
    std::vector<std::jthread> cores;
    for (int i = 0; i < 4; ++i)
      cores.emplace_back([&] {
        for (int k = 0; k < 50'000; ++k) {
          if (!all.takes_place(most))
            continue;
          too_many += inside.fetch_add(1) >= most;
          inside.fetch_sub(1);
          all.gives_place();
        }
      });
  }
  CHECK_EQ(too_many.load(), 0U);
  CHECK(all.takes_place(most));
  CHECK(all.takes_place(most)); // every place is free again
  CHECK(!all.takes_place(most));
}

TEST_CASE("servers together: an object's type is named as in the program") {
  CHECK(std::string_view(web::detail::text_of_type<int>.data()) == "int");
  CHECK(std::string_view(web::detail::text_of_type<three>.data()).ends_with("three"));
  CHECK(web::detail::made_on_each_line(std::string(100, 'x')).view().ends_with("make it const"));
}

namespace {

using secret = std::array<char, 4>;
task<void> make_slowly(made_up_network& net, secret& it, int& times) {
  ++times;
  (void)co_await net.loop().sleep_for(5_ms);
  it[0] = 'k';
}
// What a core gets: 'k', '-' when it was stopped, '!' for a failure.
task<void> get(made_up_network& net, made_once<secret>& from, io::cancel_token stop, int& times,
               std::string& got, bool fails = false) {
  const auto make = [&](secret& it) -> task<void> {
    if (fails)
      raise<io_failure>(errc::timed_out);
    return make_slowly(net, it, times);
  };
  try {
    const bool there = co_await from.get(net.loop(), stop, {}, make);
    got += there ? from.secret()[0] : '-';
  } catch (const io_failure&) {
    got += '!';
  }
}
template <class... Task>
task<void> at_once(Task... each) {
  co_await when_all(std::move(each)...);
}
task<void> press(made_up_network& net, io::cancel_source& stop) {
  (void)co_await net.loop().sleep_for(2_ms);
  stop.request_cancel();
}

} // namespace

TEST_CASE("servers together: one makes a secret, and all have it") {
  made_up_network net;
  made_once<secret> one;
  int times = 0;
  std::string got;
  net::run(net, [&](auto&) {
    return at_once(get(net, one, {}, times, got), get(net, one, {}, times, got),
                   get(net, one, {}, times, got));
  });
  CHECK(got == "kkk");
  CHECK_EQ(times, 1);
}

TEST_CASE("servers together: a secret that cannot be made fails on every core") {
  made_up_network net;
  made_once<secret> one;
  int times = 0;
  std::string got;
  net::run(net, [&](auto&) {
    return at_once(get(net, one, {}, times, got, true), get(net, one, {}, times, got));
  });
  CHECK(got == "!!");
  CHECK_EQ(times, 0); // the second, which could make one, did not try
}

TEST_CASE("servers together: when the core that makes a secret has gone, another one makes it") {
  made_up_network net;
  made_once<secret> one;
  int times = 0;
  std::string got;
  io::cancel_source stop; // for one that would wait for ever
  net::run(net, [&](auto&) {
    task<void> first = get(net, one, {}, times, got);
    first.handle().resume(); // and it ends in the middle
    return at_once(get(net, one, stop.token(), times, got), press(net, stop));
  });
  CHECK(got == "k");
  CHECK_EQ(times, 2);
}

TEST_CASE("servers together: who waits for a secret hears the stop") {
  made_up_network net;
  made_once<secret> one;
  int times = 0;
  std::string got;
  io::cancel_source stop;
  net::run(net, [&](auto&) {
    return at_once(get(net, one, {}, times, got), get(net, one, stop.token(), times, got),
                   press(net, stop));
  });
  CHECK(got == "-k");
}
