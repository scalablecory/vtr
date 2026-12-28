// What a reader of an interrupt endpoint knows after a read that failed (usb::pipe::in_doubt, by
// the rule of vtr/usb/host.hpp): whether a report is missing. Each way in which one transaction can
// fail against what the device did, in every order of three, with reports and pauses between them,
// behind a hub and on the root port. The tables are in README.md, "What the data PID tells".
#include "split_bed.hpp"

#include <array>
#include <cstdio>
#include <optional>
#include <string>
#include <vtr/testing/testing.hpp>

using namespace split_bed;

namespace {

// What happens to one read.
enum class fate : std::uint8_t {
  good,
  late,          // the driver comes when the hub has dropped the answer
  answer_lost,   // the hub's answer to the complete split does not reach the controller
  start_lost,    // the start split does not reach the hub: the device is not asked
  overrun,       // the core finds no time for it in its frame, and does not send it
  overrun_sent,  // it says so, and did
  broken,        // the hub hears the device's packet with an error, and does not take it
  repeated,      // the packet is taken, and the device does not hear so
  repeated_late, // both
  canceled,      // the reader gives up when the hub has the answer
  canceled_soon, // and before it was asked
};
constexpr std::array fates{fate::good,       fate::late,         fate::answer_lost,
                           fate::start_lost, fate::overrun,      fate::overrun_sent,
                           fate::broken,     fate::repeated,     fate::repeated_late,
                           fate::canceled,   fate::canceled_soon};

// Reads one endpoint, and knows after each report whether one before it is missing.
struct reader {
  keys_fixture* on;
  std::uint8_t sent = 0; // the number of the last report that the device was given
  std::uint8_t got = 0;  // and of the last one that came
  unsigned doubts = 0;   // the reads in doubt since then
  bool lost = false;     // whether one said that a report was lost since then
  unsigned reports = 0, missing = 0, told = 0, needless = 0;
  bool wrong = false; // a report was missing and nobody knew, or one came twice

  void send() { on->kbd.press(0, {++sent}); }

  void read(fate how) {
    waiter t(on->in, on->report());
    auto& tt = on->dev.tt;
    tt.lose_completes = how == fate::answer_lost;
    tt.lose_starts = how == fate::start_lost;
    tt.skip_starts = how == fate::overrun;
    tt.overrun_acks = how == fate::overrun_sent;
    const bool was_in_doubt = on->in.in_doubt;
    on->dev.xacterr_next = how == fate::broken;
    on->dev.miss_acks = how == fate::repeated || how == fate::repeated_late;
    on->drv.submit(t);
    if (how == fate::canceled_soon)
      t.cancel();
    tt.never = how == fate::canceled; // the hub is slow with it
    if (how == fate::late || how == fate::repeated_late || how == fate::canceled) {
      const auto starts = tt.starts;
      while (tt.starts == starts)
        on->turn();
      if (how == fate::canceled)
        t.cancel();
      else
        on->deaf = 17;
    }
    REQUIRE(on->settle(t, 60));
    if (how == fate::canceled || how == fate::overrun_sent)
      on->turns(8); // the end of its frame
    tt.never = false;
    on->dev.xacterr_next = on->dev.miss_acks = 0; // the device had nothing to send
    if (!t.status) {
      if (t.error() == io::error::io_failure || t.error() == io::error::canceled) {
        doubts += on->in.in_doubt;
        lost = lost || (!on->in.in_doubt && t.error() == io::error::io_failure);
      } else {
        doubts += on->in.in_doubt && !was_in_doubt; // the last one again, or so it seems
      }
      return;
    }
    const auto number = std::to_integer<std::uint8_t>(t.buffer.bytes()[2]);
    const auto gap = static_cast<std::uint8_t>(number - got - 1);
    const bool knows = lost || doubts > 1;
    ++reports;
    missing += gap;
    told += knows;
    needless += knows && gap == 0;
    wrong = wrong || (gap != 0 && !knows);
    got = number;
    doubts = 0;
    lost = false;
  }
  // Reports until all is known, and back to numbers that a report can have.
  void settle() {
    for (int i = 0; i < 6 || !on->kbd.reports.empty(); ++i) {
      if (i < 6)
        send();
      read(fate::good);
    }
    got = sent = 0x03; // usages 1 to 3 are errors, and no reader here looks at them
  }
};

std::string name(fate how) {
  constexpr std::array names{"good",          "late",         "answer lost",  "start lost",
                             "overrun",       "overrun sent", "broken",       "repeated",
                             "repeated late", "canceled",     "canceled soon"};
  return names[static_cast<std::size_t>(how)];
}

} // namespace

TEST_CASE("dwc2 doubt: after one read that failed, the next report tells whether one is missing") {
  struct row {
    fate how;
    bool sends;       // the device has a report when it is asked
    unsigned missing; // reports that never come: the lost one, and the one after it
  };
  constexpr row rows[] = {
      {fate::late, true, 2},          {fate::late, false, 0},
      {fate::answer_lost, true, 2},   {fate::answer_lost, false, 0},
      {fate::start_lost, true, 0},    {fate::start_lost, false, 0},
      {fate::overrun, true, 0},       {fate::overrun, false, 0},
      {fate::overrun_sent, true, 2},  {fate::overrun_sent, false, 0},
      {fate::broken, true, 0},        {fate::broken, false, 0},
      {fate::repeated, true, 0},      {fate::repeated, false, 0},
      {fate::repeated_late, true, 0}, {fate::repeated_late, false, 0},
      {fate::canceled, true, 2},      {fate::canceled, false, 0},
      {fate::canceled_soon, true, 0}, {fate::canceled_soon, false, 0},
  };
  keys_fixture f;
  for (const unsigned pauses : {0u, 3u})
    for (const row& r : rows) {
      reader x{&f, 0x03, 0x03};
      x.send();
      x.read(fate::good);
      if (r.sends)
        x.send();
      x.read(r.how);
      for (unsigned i = 0; i < pauses && f.kbd.reports.empty(); ++i)
        x.read(fate::good); // "nothing to report" settles nothing
      x.settle();
      if (x.missing != r.missing || x.told != (r.missing != 0) || x.wrong)
        std::fprintf(stderr, "  %s, %s: %u missing, told %u times\n", name(r.how).c_str(),
                     r.sends ? "a report" : "none", x.missing, x.told);
      CHECK_EQ(x.missing, r.missing);
      CHECK_EQ(x.told, r.missing != 0 ? 1u : 0u);
      CHECK(!x.wrong);
    }
}

TEST_CASE("dwc2 doubt: no report is missing unknown to the reader, whichever three reads fail") {
  keys_fixture f;
  unsigned missing = 0, told = 0, needless = 0, runs = 0;
  for (const fate a : fates)
    for (const fate b : fates)
      for (const fate c : fates)
        for (unsigned sends = 0; sends < 32; ++sends) {
          reader x{&f, 0x03, 0x03};
          unsigned step = 0;
          for (const fate how : {a, fate::good, b, c, fate::good}) {
            if ((sends >> step++) & 1)
              x.send();
            x.read(how);
          }
          x.settle();
          if (x.wrong)
            std::fprintf(stderr, "  %s, good, %s, %s, good with %u\n", name(a).c_str(),
                         name(b).c_str(), name(c).c_str(), sends);
          CHECK(!x.wrong);
          missing += x.missing != 0;
          told += x.told != 0;
          needless += x.needless;
          ++runs;
        }
  CHECK(missing > runs / 4);   // else this has shown nothing
  CHECK(needless != 0);        // two in doubt cannot be told from none
  CHECK(told < runs * 9 / 10); // most of these runs have two reads in doubt
}

TEST_CASE("dwc2 doubt: a device that never changes its data PID is told as losing reports") {
  keys_fixture f;
  f.dev.miss_acks = 1000; // each packet again and again, as it was
  reader x{&f, 0x03, 0x03};
  x.send();
  for (int i = 0; i < 4; ++i) {
    waiter t(f.in, f.report());
    REQUIRE(f.finish(t, 24));
    CHECK_EQ(t.status.has_value(), i == 0);
    if (i != 0) // the first time it may have been the acknowledgement
      CHECK(t.error() == (i == 1 ? io::error::timed_out : io::error::io_failure));
  }
}

TEST_CASE("dwc2 doubt: after a halt no packet is dropped in silence before one has come") {
  for (const bool agree : {true, false}) {
    keys_fixture f;
    reader x{&f, 0x03, 0x03};
    x.send();
    x.read(fate::good); // the device is at DATA1
    CHECK(f.in.settled);
    f.kbd.halted = true;
    waiter halt(f.in, f.report());
    REQUIRE(f.finish(halt, 24));
    CHECK(halt.error() == io::error::unsupported);
    CHECK(!f.in.settled);
    CHECK(!f.in.in_doubt);
    f.kbd.halted = false;
    f.in.toggle = agree; // the device is at DATA1 still
    x.send();
    waiter next(f.in, f.report());
    REQUIRE(f.finish(next, 24));
    CHECK_EQ(next.status.has_value(), agree);
    CHECK(agree || next.error() == io::error::io_failure);
  }
}

TEST_CASE("dwc2 doubt: a pipe that begins against a device at DATA1 tells of the first packet") {
  keys_fixture f;
  reader x{&f, 0x03, 0x03};
  x.send();
  x.read(fate::good);
  f.in = usb::pipe{f.in.address, 1,         usb::direction::in, usb::transfer_type::interrupt, 8,
                   10,           f.in.speed};
  x.send();
  waiter first(f.in, f.report());
  REQUIRE(f.finish(first, 24));
  REQUIRE(!first.status);
  CHECK(first.error() == io::error::io_failure);
  x.send();
  waiter second(f.in, f.report());
  REQUIRE(f.finish(second, 24));
  CHECK(second.status.has_value());
}

TEST_CASE("dwc2 doubt: on the root port an error loses nothing, and a repeat is dropped") {
  host_dma dma;
  sim_dwc2 dev(dma);
  keyboard_model kbd(usb::speed::low);
  driver drv;
  dev.attach(&kbd);
  REQUIRE(drv.init(dev.bus(), dma).has_value());
  drv.set_port_reset(true);
  drv.set_port_reset(false);
  kbd.configuration = 1;
  usb::pipe in{0, 1, usb::direction::in, usb::transfer_type::interrupt, 8, 10, usb::speed::low};
  alignas(64) std::array<std::byte, 8> room{};
  const auto read = [&]() -> std::optional<unsigned> {
    waiter t(in, lease::borrow(room));
    drv.submit(t);
    for (int i = 0; i < 20 && !t.done; ++i) {
      dev.step();
      drv.poll();
    }
    REQUIRE(t.done);
    if (t.status)
      return std::to_integer<unsigned>(t.buffer.bytes()[2]);
    CHECK_EQ(t.error() == io::error::io_failure, in.in_doubt && dev.repeats == 0);
    return std::nullopt;
  };
  for (std::uint8_t key = 4; key < 7; ++key)
    kbd.press(0, {key});
  dev.xacterr_next = 1;
  CHECK(!read());
  CHECK(in.in_doubt);
  CHECK(read() == 4u);
  CHECK(!in.in_doubt);
  dev.miss_acks = 1;
  CHECK(read() == 5u);
  CHECK(!read()); // the same once more
  CHECK_EQ(dev.repeats, 1u);
  CHECK(in.in_doubt); // or so it seems
  CHECK(read() == 6u);
  CHECK(!in.in_doubt);
  drv.shutdown();
  CHECK(dev.violations.empty());
}
