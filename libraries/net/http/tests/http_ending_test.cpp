// How a connection ends (vtr/http/detail/server_ending.hpp), without a connection: every
// combination of what its sends, its last request and the server's stop have said.
#include <vtr/http/detail/server_ending.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using http::detail::connection_ending;
using how = connection_ending::close;

namespace {
constexpr time::duration timeout = time::seconds(30);
constexpr time::instant at(int seconds) { return time::instant{} + time::seconds(1000 + seconds); }
} // namespace

TEST_CASE("http ending: what the close does, for every combination that there can be") {
  enum class last { none, more, write, flush, end, flush_end };
  int reset = 0, late = 0, flushed = 0, orderly = 0;
  const auto walk = [&](bool answered) {
    for (const last sent :
         {last::none, last::more, last::write, last::flush, last::end, last::flush_end})
      for (const bool waited : {false, true})
        for (const bool cut : {false, true})
          for (const bool stopped : {false, true}) {
            if (waited && cut) // an answer that was cut is a request's
              continue;
            connection_ending e;
            if (answered)
              e.answered();
            if (sent != last::none) {
              const io::write_mode mode = sent == last::more    ? io::write_mode(io::more)
                                          : sent == last::write ? io::write_mode(io::write)
                                          : sent == last::flush ? io::write_mode(io::flush)
                                          : sent == last::end   ? io::write | io::end
                                                                : io::flush | io::end;
              (void)e.begins(mode, at(0), timeout, stopped);
              e.sending(true);
              e.sending(false);
            }
            const bool keeps = sent == last::more || sent == last::write;
            CHECK_EQ(e.may_keep(), keeps);
            if (sent != last::none) {
              CHECK(e.sent(true));
              connection_ending broken = e;
              CHECK(!broken.sent(false));
              CHECK(broken.how() == how::orderly); // nothing goes after it
            }
            if (waited)
              e.without_request(true);
            if (cut)
              e.cut_short();
            const how does = e.how();
            CHECK(does == (cut     ? (answered ? how::late_reset : how::reset)
                           : keeps ? how::flush_first
                                   : how::orderly));
            CHECK_EQ(e.ends_with_stop(), waited);
            ++(does == how::reset         ? reset
               : does == how::late_reset  ? late
               : does == how::flush_first ? flushed
                                          : orderly);
          }
  };
  walk(false);
  walk(true);
  CHECK_EQ(reset, 12);
  CHECK_EQ(late, 12);
  CHECK_EQ(flushed, 16);
  CHECK_EQ(orderly, 32);
}

TEST_CASE("http ending: a send before the stop has its own time") {
  connection_ending e;
  CHECK(e.begins(io::write, at(0), timeout, false) == at(30));
  CHECK(e.begins(io::write, at(100), timeout, false) == at(130));
  CHECK(!e.over(at(5000)));
}

TEST_CASE("http ending: sends after a stop that found one under way end a timeout after the stop") {
  connection_ending e;
  (void)e.begins(io::write, at(0), timeout, false);
  e.sending(true);
  e.stopped(at(10), timeout);
  e.sending(false);
  CHECK(e.begins(io::write, at(12), timeout, true) == at(40));
  CHECK(e.begins(io::write, at(35), timeout, true) == at(40));
  CHECK(!e.over(at(39)));
  CHECK(e.over(at(40)));
}

TEST_CASE("http ending: after a stop that found no send their time begins with the first") {
  connection_ending e;
  (void)e.begins(io::write, at(0), timeout, false);
  e.sending(true);
  e.sending(false);
  e.stopped(at(10), timeout);
  CHECK(!e.over(at(5000)));
  CHECK(e.begins(io::write, at(500), timeout, true) == at(530));
  CHECK(e.begins(io::write, at(520), timeout, true) == at(530));
  CHECK(e.over(at(530)));
}

TEST_CASE("http ending: a connection with a part of a request's head doesn't end with the stop") {
  connection_ending e;
  e.without_request(false);
  CHECK(!e.ends_with_stop());
}
