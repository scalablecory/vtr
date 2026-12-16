// The NTP clock as JSON (vtr/web/time_json.hpp): a reading of each quality, and a status
// with and without a service, written into a response as a handler's result is; the whole
// text compared, so a member's name, unit, order and absence are each checked. A status
// that does not fit the response, or holds a NaN, is the 500.
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/io/address.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/time_json.hpp>

namespace web = vtr::web;
namespace ntp = vtr::ntp;
namespace io = vtr::io;
using std::string_view_literals::operator""sv;

namespace {

// 2026-12-15T10:20:30.123Z as Unix nanoseconds.
constexpr std::int64_t at_ns = 1'797'330'030'123'000'000;

// What a result wrote: the status, its content type and the body.
struct written {
  std::uint16_t status = 0;
  std::string content_type;
  std::string body;
};

// Writes `value` as a handler's result into a response of `buffer_size` bytes.
template <class T>
written write(const T& value, std::uint32_t buffer_size = 4096) {
  std::vector<std::byte> memory(vtr::buffer_pool::memory_required(buffer_size, 1));
  vtr::buffer_pool pool(memory, buffer_size, 1);
  vtr::lease out = pool.try_acquire(vtr::http::response::header_room);
  written w;
  {
    vtr::http::response rs(out);
    web::body_writer<T>::write(rs, value);
    w.status = rs.status;
    w.content_type = std::string(rs.content_type);
    const auto bytes = out.bytes();
    w.body.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
  }
  return w;
}

web::wall_time synchronized_time() {
  return {.unix_ns = at_ns,
          .offset = 0.25,
          .since_sync = 12.5,
          .stratum = 2,
          .leap = 0,
          .quality = web::time_quality::synchronized};
}

// A status with every member present: two sources (an IPv4 one with a sample, an IPv6 one
// without), one replacement, a system with an update and a peer.
web::time_status full_status() {
  web::time_status st;
  st.name = "pool.ntp.org";
  st.wanted = 4;
  st.system = {.synchronized = true,
               .stratum = 2,
               .leap = 0,
               .poll = 6,
               .offset = -0.5,
               .jitter = 0.125,
               .frequency = 1.5e-5,
               .root_delay = 0.0625,
               .root_dispersion = 0.03125,
               .since_update = 32.0,
               .system_peer = 0,
               .sources = 2,
               .steps = 1,
               .updates = 7};
  st.sources[0] = {.server = io::ipv6_endpoint(
                       io::ipv4_endpoint(io::ipv4_address::from_octets(192, 0, 2, 1), ntp::port)),
                   .state = {.state = ntp::source_state::selected,
                             .reach = 255,
                             .stratum = 1,
                             .leap = 0,
                             .poll = 6,
                             .has_sample = true,
                             .offset = 0.001,
                             .delay = 0.002,
                             .dispersion = 0.003,
                             .jitter = 0.004,
                             .root_delay = 0.5,
                             .root_dispersion = 0.75,
                             .sent = 9,
                             .accepted = 8,
                             .kisses = 1},
                   .since_added = 100.0};
  st.sources[1] = {.server = io::ipv6_endpoint(
                       io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 1), 1123),
                   .state = {.state = ntp::source_state::pending,
                             .reach = 0,
                             .stratum = 0,
                             .leap = 3,
                             .poll = -1,
                             .has_sample = false,
                             .sent = 2},
                   .since_added = 5.0};
  st.source_count = 2;
  st.replaced[0] = {.server = io::ipv6_endpoint(
                        io::ipv4_endpoint(io::ipv4_address::from_octets(192, 0, 2, 9), ntp::port)),
                    .ago = 60.0,
                    .why = ntp::replace_reason::refused};
  st.replaced_count = 1;
  st.pool = {.lookups = 1,
             .lookup_failures = 2,
             .added = 3,
             .replaced_unreachable = 4,
             .replaced_refused = 5,
             .replaced_unselected = 6,
             .duplicates = 7,
             .held_out = 8,
             .short_answers = 9,
             .unheld = 10,
             .blocked = 11};
  st.now = synchronized_time();
  return st;
}

} // namespace

TEST_CASE("web-json time: an RTC reading is its time and quality alone") {
  const web::wall_time rtc{.unix_ns = at_ns, .offset = 1.0, .since_sync = 2.0, .stratum = 5};
  const auto w = write(web::reading(rtc));
  CHECK_EQ(w.status, 200);
  CHECK_EQ(w.content_type, "application/json");
  CHECK_EQ(w.body, R"({"time":"2026-12-15T10:20:30.123Z","quality":"rtc"})"sv);
}

TEST_CASE("web-json time: an NTP reading has its stratum, offset and age in seconds") {
  CHECK_EQ(write(web::reading(synchronized_time())).body,
           R"({"time":"2026-12-15T10:20:30.123Z","quality":"synchronized","stratum":2,)"
           R"("offset_s":0.25,"since_sync_s":12.5})"sv);
  web::wall_time past = synchronized_time();
  past.quality = web::time_quality::past_holdover;
  past.since_sync = 90000.0;
  past.offset = -0.125;
  past.stratum = 3;
  CHECK_EQ(write(web::reading(past)).body,
           R"({"time":"2026-12-15T10:20:30.123Z","quality":"past_holdover","stratum":3,)"
           R"("offset_s":-0.125,"since_sync_s":90000})"sv);
}

TEST_CASE("web-json time: a status writes every member, in seconds, ppm and poll exponents, "
          "a server as the text page writes it, and leaves out what a source has not measured") {
  const auto w = write(full_status());
  CHECK_EQ(w.status, 200);
  CHECK_EQ(w.content_type, "application/json");
  CHECK_EQ(w.body,
           R"({"name":"pool.ntp.org","wanted":4,)"
           R"("time":{"time":"2026-12-15T10:20:30.123Z","quality":"synchronized","stratum":2,)"
           R"("offset_s":0.25,"since_sync_s":12.5},)"
           R"("system":{"synchronized":true,"stratum":2,"leap":0,"poll_log2_s":6,"offset_s":-0.5,)"
           R"("jitter_s":0.125,"frequency_ppm":15,"root_delay_s":0.0625,)"
           R"("root_dispersion_s":0.03125,"since_update_s":32,"system_peer":0,"sources":2,)"
           R"("steps":1,"updates":7},)"
           R"("sources":[{"server":"192.0.2.1:123","state":"selected","reach":255,"stratum":1,)"
           R"("leap":0,"poll_log2_s":6,"offset_s":0.001,"delay_s":0.002,"dispersion_s":0.003,)"
           R"("jitter_s":0.004,"root_delay_s":0.5,"root_dispersion_s":0.75,"sent":9,"accepted":8,)"
           R"("kisses":1,"since_added_s":100},)"
           R"({"server":"[2001:db8::1]:1123","state":"pending","reach":0,"stratum":0,"leap":3,)"
           R"("poll_log2_s":-1,"root_delay_s":0,"root_dispersion_s":0,"sent":2,"accepted":0,)"
           R"("kisses":0,"since_added_s":5}],)"
           R"("replaced":[{"server":"192.0.2.9:123","ago_s":60,"why":"refused"}],)"
           R"("pool":{"lookups":1,"lookup_failures":2,"added":3,"replaced_unreachable":4,)"
           R"("replaced_refused":5,"replaced_unselected":6,"duplicates":7,"held_out":8,)"
           R"("short_answers":9,"unheld":10,"blocked":11}})"sv);
}

TEST_CASE("web-json time: the system is synchronized as the clock is, the text page's view: from "
          "the step, with the clock's stratum and leap, and not past the holdover") {
  // A step set the clock; the discipline has had no update, so ntp's system is not yet
  // synchronized (stratum 16, leap 3).
  web::time_status stepped = full_status();
  stepped.system.synchronized = false;
  stepped.system.stratum = 16;
  stepped.system.leap = 3;
  stepped.system.since_update.reset();
  stepped.system.system_peer.reset();
  stepped.system.updates = 0;
  const auto has = [](const web::time_status& status, std::string_view part) {
    return write(status).body.find(part) != std::string::npos;
  };
  CHECK(has(stepped, R"("system":{"synchronized":true,"stratum":2,"leap":0,)"));
  web::time_status past = full_status();
  past.now->quality = web::time_quality::past_holdover;
  CHECK(has(past, R"("system":{"synchronized":false,"stratum":2,"leap":0,)"));
  web::time_status rtc = stepped;
  rtc.now = web::wall_time{.unix_ns = at_ns};
  CHECK(has(rtc, R"("system":{"synchronized":false,"stratum":16,"leap":3,)"));
}

TEST_CASE("web-json time: a status with no service and no time has no name, time, update or "
          "peer, and empty lists") {
  const auto w = write(web::time_status{});
  CHECK_EQ(w.status, 200);
  CHECK_EQ(w.body,
           R"({"wanted":0,"system":{"synchronized":false,"stratum":16,"leap":3,"poll_log2_s":0,)"
           R"("offset_s":0,"jitter_s":0,"frequency_ppm":0,"root_delay_s":0,"root_dispersion_s":0,)"
           R"("sources":0,"steps":0,"updates":0},"sources":[],"replaced":[],)"
           R"("pool":{"lookups":0,"lookup_failures":0,"added":0,"replaced_unreachable":0,)"
           R"("replaced_refused":0,"replaced_unselected":0,"duplicates":0,"held_out":0,)"
           R"("short_answers":0,"unheld":0,"blocked":0}})"sv);
}

TEST_CASE("web-json time: a status that does not fit the response, or holds a NaN, is 500 "
          "with no body") {
  const auto small = write(full_status(), 1024); // 512 bytes of body: the status is twice that
  CHECK_EQ(small.status, 500);
  CHECK(small.body.empty());
  web::time_status nan = full_status();
  nan.system.jitter = std::numeric_limits<double>::quiet_NaN();
  const auto w = write(nan);
  CHECK_EQ(w.status, 500);
  CHECK(w.body.empty());
}
