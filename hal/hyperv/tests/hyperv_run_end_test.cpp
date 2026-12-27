// How a run ends (detail/run_end.hpp): what happened in it, against what the machine does next and
// what the caller hears.
#include <string>
#include <vtr/hyperv/detail/run_end.hpp>
#include <vtr/testing/testing.hpp>

namespace {

namespace hv = vtr::hyperv;
using hv::detail::run_end;
using hv::detail::run_gives;
using vtr::time::seconds;

constexpr const char* own_reason = "the program's own reason";

struct row {
  bool program_well, host_silent, host_lets_go, wish;
  // What follows.
  bool stops_devices;
  int leave_seconds;
  run_gives gives;
  bool next_waits_long; // for the leave to be made up for; where the host did not let go
};

constexpr row rows[]{
    {true, false, true, false, true, 200, run_gives::result, false},
    {true, false, true, true, true, 200, run_gives::result, false}, // the program has the last word
    {true, false, false, false, true, 200, run_gives::result, false}, // the host had time enough
    {true, true, true, false, false, 1, run_gives::result, false},
    {true, true, false, false, false, 1, run_gives::result, false}, // it answers nothing
    {false, false, true, false, false, 1, run_gives::failure, false},
    {false, false, true, true, false, 1, run_gives::wish, false},
    {false, false, false, false, false, 1, run_gives::failure, true}, // it had only a second
    {false, false, false, true, false, 1, run_gives::wish, true},
    {false, true, true, false, false, 1, run_gives::failure, false},
    {false, true, false, false, false, 1, run_gives::failure, false},
    {false, true, false, true, false, 1, run_gives::wish, false},
};

} // namespace

TEST_CASE("run end: each way in which a run ends") {
  for (const row& each : rows) {
    run_end end;
    end.begin();
    if (each.program_well)
      end.program_returned();
    if (each.host_silent)
      end.host_is_silent();
    CHECK_EQ(end.stops_devices(), each.stops_devices);
    CHECK(end.leave_within() == seconds(each.leave_seconds));
    if (each.host_lets_go)
      end.left();
    else
      end.not_left("kept");
    CHECK(end.gives(each.wish) == each.gives);
    CHECK_EQ(end.behind(), !each.host_lets_go);
    if (!each.host_lets_go)
      CHECK(end.made_up_within() == seconds(each.next_waits_long ? 200 : 1));
    CHECK_EQ(std::string(end.trouble() != nullptr ? end.trouble() : "none"),
             std::string(each.host_lets_go ? "none" : "kept"));
  }
}

TEST_CASE("run end: of two troubles the last one is told, and a new run forgets it") {
  run_end end;
  end.begin();
  end.program_returned();
  end.device_failed();
  CHECK_EQ(std::string(end.trouble()), std::string(hv::describe(hv::guest_error::device_failed)));
  end.not_left("kept");
  CHECK_EQ(std::string(end.trouble()), std::string("kept"));
  end.program_failed(own_reason);
  CHECK_EQ(std::string(end.trouble()), std::string(own_reason));
  end.begin();
  CHECK(end.trouble() == nullptr);
  CHECK(!end.returned());
  CHECK(end.behind()); // until a leave succeeds
  end.left();
  CHECK(!end.behind());
}

TEST_CASE("run end: a leave that brings somebody's memory back has its whole time") {
  for (const bool well : {true, false}) {
    run_end end;
    end.begin();
    if (well)
      end.program_returned();
    end.host_is_silent();
    end.memory_is_lent();
    CHECK(!end.stops_devices());
    CHECK(end.leave_within() == seconds(200));
    end.begin(); // the next run lent nothing
    end.host_is_silent();
    CHECK(end.leave_within() == seconds(1));
  }
  run_end end;
  end.begin();
  end.memory_is_lent();
  end.not_left("kept");
  CHECK(end.made_up_within() == seconds(1)); // it had time enough
}

TEST_CASE("run end: a silence of the run before is not one of this run") {
  run_end end;
  end.begin();
  end.host_is_silent();
  end.begin();
  end.program_returned();
  CHECK(end.stops_devices());
}
