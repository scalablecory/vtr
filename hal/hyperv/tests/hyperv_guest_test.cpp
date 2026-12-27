// guest::run and the drivers' calls that take their machine (guest.hpp), on the simulated host.
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include <vtr/hyperv/guest.hpp>
#include <vtr/hyperv/storvsc.hpp>
#include <vtr/hyperv/testing/machine.hpp>
#include <vtr/hyperv/testing/storvsp_model.hpp>
#include <vtr/hyperv/testing/time_sync_model.hpp>
#include <vtr/io/must.hpp>
#include <vtr/testing/testing.hpp>

namespace {

namespace hv = vtr::hyperv;
namespace sim = vtr::hyperv::testing;
using hv::channel_message_type;
using vtr::time::seconds;

struct pc {
  sim::hypervisor hypervisor;
  sim::virtual_loop clock;
  sim::vmbus_host host{hypervisor, clock};
  sim::time_service time{host, clock};
  sim::storvsp controller{host};
  sim::scsi_disk disk;
  vtr::time::instant start = clock.now();

  pc() {
    host.add(time.device);
    host.add(controller.device);
    controller.attach(disk, 0);
  }
  ~pc() {
    for (const std::string& each : host.violations)
      CHECK_EQ(each, std::string("no violation"));
  }
  [[nodiscard]] double took() const { return static_cast<double>((clock.now() - start).ns) / 1e9; }
};

// What leaves `call`: its text, and its kind and code for the checks below.
struct left_with {
  std::string text = "nothing";
  vtr::errc code{};
  bool io = false, space = false;
};
template <class Call>
left_with caught(Call call) {
  left_with out;
  try {
    call();
  } catch (const vtr::failure& failed) {
    out = {failed.what(), failed.code(), dynamic_cast<const vtr::io_failure*>(&failed) != nullptr,
           dynamic_cast<const vtr::out_of_space*>(&failed) != nullptr};
  } catch (const std::exception& other) {
    out.text = other.what();
  }
  return out;
}
std::string said(hv::guest_error code) { return hv::describe(code); }

vtr::task<int> answer(int value) { co_return value; }
vtr::task<void> nothing() { co_return; }
vtr::task<int> fail_own() {
  throw std::runtime_error("the program's own");
  co_return 0;
}
vtr::task<void> start(hv::guest& vm, hv::storvsc& controller, hv::storvsc_options options = {}) {
  co_await controller.start(vm.first(hv::scsi_class), options);
}
vtr::task<void> start_and_fail(hv::guest& vm, hv::storvsc& controller) {
  co_await controller.start(vm.first(hv::scsi_class));
  throw std::runtime_error("the program's own");
}
vtr::task<int> use_disk(hv::guest& vm, hv::storvsc& controller) {
  co_await controller.start(vm.first(hv::scsi_class));
  hv::storvsc_disk disk(controller, {.lun = 0});
  co_await disk.open(vm);
  const auto read = co_await vtr::io::must(disk.read_blocks(3, 1, vm.pages(1)));
  co_return std::to_integer<int>(read.buffer.bytes()[7]);
}
vtr::task<hv::host_time> ask_time(hv::guest& vm) { co_return co_await hv::read_host_time(vm); }
// The same of a clock that says nothing, and then other work for as long as `span`.
vtr::task<int> ask_and_wait(hv::guest& vm, vtr::time::duration span) {
  int out = 0;
  try {
    (void)co_await hv::read_host_time(vm);
  } catch (const vtr::io_failure&) {
    out = 7;
  }
  (void)co_await vm.loop().sleep_for(span);
  co_return out;
}
// Catches what the driver says, and ends well.
vtr::task<int> swallow(hv::guest& vm, hv::storvsc& controller) {
  int failures = 0;
  try {
    co_await controller.start(vm.first(hv::scsi_class));
  } catch (const vtr::failure&) {
    ++failures;
  }
  co_return failures;
}

} // namespace

TEST_CASE("guest: run gives what the program returned, and leaves the bus") {
  pc pc;
  sim::machine vm(pc.host);
  CHECK_EQ(vm.run(answer(7)), 7);
  CHECK(!vm.bus().connected());
  CHECK_EQ(pc.host.count(channel_message_type::unload), std::size_t{1});
  vm.run(nothing()); // and again
  CHECK_EQ(pc.host.count(channel_message_type::unload), std::size_t{2});
}

TEST_CASE("guest: a value that cannot be copied or made from nothing") {
  pc pc;
  sim::machine vm(pc.host);
  struct held {
    explicit held(int number) : value(std::make_unique<int>(number)) {}
    std::unique_ptr<int> value;
  };
  const auto make = [](int value) -> vtr::task<held> { co_return held(value); };
  CHECK_EQ(*vm.run(make(5)).value, 5);
}

TEST_CASE("guest: a disk starts in three lines, and all memory comes back") {
  pc pc;
  pc.disk.stable[3 * 512 + 7] = std::byte{42};
  sim::machine vm(pc.host);
  {
    hv::storvsc controller(vm);
    CHECK_EQ(vm.run(use_disk(vm, controller), controller), 42);
    CHECK(!controller.running());
  }
  CHECK_EQ(vm.pages_out(), 0);
  CHECK_EQ(pc.host.gpadls(), std::size_t{0});
}

TEST_CASE("guest: the program's own failure leaves run, after the machine is in order") {
  pc pc;
  sim::machine vm(pc.host);
  hv::storvsc controller(vm);
  CHECK_EQ(caught([&] { (void)vm.run(fail_own()); }).text, std::string("the program's own"));
  CHECK_EQ(caught([&] { vm.run(start_and_fail(vm, controller), controller); }).text,
           std::string("the program's own"));
  CHECK(!vm.bus().connected());
  CHECK_EQ(vm.pages_out(), 0);
}

TEST_CASE("guest: a leave that fails takes nothing from the program's result, and is told") {
  pc pc;
  pc.host.mute = {channel_message_type::unload};
  sim::machine vm(pc.host);
  CHECK_EQ(vm.run(answer(7)), 7);
  CHECK(pc.took() > 99); // nothing said before that the host is silent: it may flush its disks
  REQUIRE(vm.trouble() != nullptr);
  CHECK_EQ(std::string(vm.trouble()), said(hv::guest_error::memory_kept));
}

TEST_CASE("guest: a program that failed says so a second later, whatever the leave does") {
  pc pc;
  pc.host.mute = {channel_message_type::unload};
  sim::machine vm(pc.host);
  CHECK_EQ(caught([&] { (void)vm.run(fail_own()); }).text, std::string("the program's own"));
  CHECK(pc.took() >= 1);
  CHECK(pc.took() < 1.5);
  CHECK(vm.trouble() != nullptr);
}

TEST_CASE("guest: nothing went wrong in a run in order, also after one that had trouble") {
  pc pc;
  pc.host.late[channel_message_type::unload] = seconds(101);
  sim::machine vm(pc.host);
  CHECK_EQ(vm.run(answer(1)), 1);
  CHECK(vm.trouble() != nullptr);
  pc.clock.follow(pc.clock.now() + seconds(5));
  pc.host.late.clear();
  CHECK_EQ(vm.run(answer(2)), 2);
  CHECK(vm.trouble() == nullptr);
}

TEST_CASE("guest: a run after a leave that was cut short waits for that leave first") {
  pc pc;
  pc.host.late[channel_message_type::unload] = seconds(30);
  sim::machine vm(pc.host);
  hv::storvsc controller(vm);
  // The program fails with the controller running, so the leave has a second.
  CHECK_EQ(caught([&] { vm.run(start_and_fail(vm, controller), controller); }).text,
           std::string("the program's own"));
  CHECK(vm.trouble() != nullptr);
  CHECK(vm.pages_out() > 0);
  pc.host.late.clear();
  pc.disk.stable[3 * 512 + 7] = std::byte{42};
  CHECK_EQ(vm.run(use_disk(vm, controller), controller), 42);
  CHECK(pc.took() >= 30);
  CHECK(pc.took() < 30.5);
  CHECK(vm.trouble() == nullptr);
  CHECK_EQ(vm.pages_out(), 0);
}

TEST_CASE("guest: a run after a silent host's leave asks for a second, until it is answered") {
  // The host was silent in the run that failed, or for all the time that a leave has.
  for (const bool in_run : {true, false}) {
    pc pc;
    if (in_run)
      pc.controller.mute = {7};
    pc.host.late[channel_message_type::unload] = seconds(150);
    sim::machine vm(pc.host);
    hv::storvsc controller(vm);
    if (in_run)
      CHECK(caught([&] { vm.run(start(vm, controller), controller); }).io);
    else
      CHECK_EQ(vm.run(answer(1)), 1);
    for (int i = 0; i < 2; ++i) {
      const double before = pc.took();
      const left_with early = caught([&] { (void)vm.run(answer(1), controller); });
      CHECK_EQ(early.text, said(hv::guest_error::memory_kept));
      CHECK(early.io);
      CHECK(early.code == vtr::errc::timed_out);
      CHECK(pc.took() < before + 2.5); // it is asked for, and left again
    }
    pc.controller.mute.clear();
    pc.host.late.clear();
    pc.clock.follow(pc.clock.now() + seconds(150));
    CHECK_EQ(vm.run(use_disk(vm, controller), controller), 0);
    CHECK(vm.trouble() == nullptr);
    CHECK_EQ(vm.pages_out(), 0);
  }
}

TEST_CASE("guest: a leave that was hurried in vain and then waited for to its end is silence") {
  pc pc;
  pc.host.mute = {channel_message_type::unload};
  sim::machine vm(pc.host);
  CHECK_EQ(caught([&] { (void)vm.run(fail_own()); }).text, std::string("the program's own"));
  CHECK_EQ(caught([&] { (void)vm.run(answer(1)); }).text, said(hv::guest_error::memory_kept));
  CHECK(pc.took() > 100);
  const double before = pc.took();
  CHECK_EQ(caught([&] { (void)vm.run(answer(1)); }).text, said(hv::guest_error::memory_kept));
  CHECK(pc.took() < before + 2.5);
}

TEST_CASE("guest: a host that misses the first contact, or an unload, is met again") {
  {
    pc pc;
    pc.host.mute = {channel_message_type::initiate_contact, channel_message_type::unload};
    sim::machine vm(pc.host);
    CHECK_EQ(caught([&] { (void)vm.run(answer(1)); }).text, said(hv::guest_error::bus_silent));
    CHECK(pc.took() < 11.5);
    REQUIRE(vm.trouble() != nullptr); // it has not been left either
    CHECK_EQ(std::string(vm.trouble()), said(hv::guest_error::memory_kept));
    const double before = pc.took(); // it was silent, so it is asked for a second
    CHECK_EQ(caught([&] { (void)vm.run(answer(1)); }).text, said(hv::guest_error::memory_kept));
    CHECK(pc.took() < before + 2.5);
  }
  {
    pc pc;
    pc.host.mute = {channel_message_type::initiate_contact};
    sim::machine vm(pc.host);
    CHECK_EQ(caught([&] { (void)vm.run(answer(1)); }).text, said(hv::guest_error::bus_silent));
    CHECK(vm.trouble() == nullptr);
    pc.host.mute.clear();
    CHECK_EQ(vm.run(answer(2)), 2);
  }
  {
    pc pc;
    pc.host.failing = {channel_message_type::unload};
    pc.host.post_failure = 5;
    sim::machine vm(pc.host);
    CHECK_EQ(vm.run(answer(1)), 1);
    REQUIRE(vm.trouble() != nullptr);
    CHECK(vm.trouble() != said(hv::guest_error::memory_kept)); // the hypervisor's own reason
    CHECK_EQ(caught([&] { (void)vm.run(answer(2)); }).text, said(hv::guest_error::memory_kept));
    pc.host.failing.clear();
    CHECK_EQ(vm.run(answer(3)), 3);
    CHECK(vm.trouble() == nullptr);
  }
}

TEST_CASE("guest: a device whose stop fails in a way of its own does not keep the machine") {
  struct odd {
    bool poll() noexcept { return false; }
    vtr::task<void> stop() {
      throw std::runtime_error("no failure of ours");
      co_return;
    }
  };
  pc pc;
  sim::machine vm(pc.host);
  odd device;
  // Before the program it says that the device cannot be used, and after it nothing is lost.
  CHECK_EQ(caught([&] { (void)vm.run(answer(7), device); }).text,
           std::string("no failure of ours"));
  CHECK(!vm.bus().connected());
  struct late_odd : odd {
    bool ran = false;
    vtr::task<void> stop() {
      if (ran)
        throw std::runtime_error("no failure of ours");
      co_return;
    }
  };
  late_odd later;
  const auto use = [](late_odd& it) -> vtr::task<int> {
    it.ran = true;
    co_return 7;
  };
  CHECK_EQ(vm.run(use(later), later), 7);
  REQUIRE(vm.trouble() != nullptr);
  CHECK_EQ(std::string(vm.trouble()), said(hv::guest_error::device_failed));
  CHECK(!vm.bus().connected());
}

TEST_CASE("guest: a device's teardown that is not answered is no trouble when the leave is") {
  pc pc;
  pc.host.mute = {channel_message_type::gpadl_teardown};
  sim::machine vm(pc.host);
  hv::storvsc controller(vm);
  CHECK_EQ(vm.run(use_disk(vm, controller), controller), 0);
  CHECK(pc.took() >= 10);
  CHECK(pc.took() < 11.5);
  CHECK(vm.trouble() == nullptr);
  CHECK_EQ(vm.pages_out(), 0);
  pc.host.mute.clear();
  CHECK_EQ(vm.run(use_disk(vm, controller), controller), 0); // it starts again
}

TEST_CASE("guest: after the first silent device only the leave is waited for") {
  pc pc;
  sim::storvsp other(pc.host);
  pc.host.add(other.device);
  sim::machine vm(pc.host);
  hv::storvsc first(vm), second(vm);
  const auto start_both = [](hv::guest& at, hv::storvsc& a, hv::storvsc& b,
                             sim::vmbus_host& host) -> vtr::task<int> {
    co_await a.start({&at, at.bus().find_offer(hv::scsi_class, 0)});
    co_await b.start({&at, at.bus().find_offer(hv::scsi_class, 1)});
    host.mute = {channel_message_type::gpadl_teardown, channel_message_type::unload};
    co_return 7;
  };
  CHECK_EQ(vm.run(start_both(vm, first, second, pc.host), first, second), 7);
  CHECK(pc.took() >= 11); // 10 s for one of them, and one for the leave
  CHECK(pc.took() < 11.5);
}

TEST_CASE("guest: a silence of an hour ago does not hurry the leave") {
  for (const bool long_ago : {true, false}) {
    pc pc;
    pc.time.silent = true;
    pc.host.late[channel_message_type::unload] = seconds(3);
    sim::machine vm(pc.host);
    CHECK_EQ(vm.run(ask_and_wait(vm, seconds(long_ago ? 3600 : 4))), 7);
    CHECK((vm.trouble() == nullptr) == long_ago);
  }
}

TEST_CASE("guest: a silence of the run before does not hurry the leave") {
  pc pc;
  pc.time.silent = true;
  sim::machine vm(pc.host);
  CHECK_EQ(vm.run(ask_and_wait(vm, seconds(0))), 7);
  CHECK(vm.trouble() == nullptr);
  pc.host.late[channel_message_type::unload] = seconds(3);
  CHECK_EQ(vm.run(answer(1)), 1);
  CHECK(vm.trouble() == nullptr);
}

TEST_CASE("guest: a device whose own work fails at the end is told, not thrown") {
  struct failing {
    vtr::exec::executor* loop;
    bool poll() noexcept { return false; }
    vtr::task<void> keep(vtr::io::cancel_token stop) {
      (void)co_await loop->sleep_for(seconds(1000), stop);
      throw std::runtime_error("no failure of ours");
    }
  };
  pc pc;
  sim::machine vm(pc.host);
  failing device{&vm.loop()};
  CHECK_EQ(vm.run(answer(7), device), 7);
  REQUIRE(vm.trouble() != nullptr);
  CHECK_EQ(std::string(vm.trouble()), said(hv::guest_error::device_failed));
  CHECK(!vm.bus().connected());
}

TEST_CASE("guest: after a wait in vain the reason comes a second later") {
  pc pc;
  pc.controller.mute = {7};
  pc.host.mute = {channel_message_type::unload};
  sim::machine vm(pc.host);
  hv::storvsc controller(vm);
  const left_with got = caught([&] { vm.run(start(vm, controller), controller); });
  CHECK_EQ(got.text, said(hv::guest_error::controller_silent));
  CHECK(got.io);
  CHECK(pc.took() >= 11); // 10 s for the controller, and one for the leave
  CHECK(pc.took() < 11.5);
}

TEST_CASE("guest: a program that caught the silence is not kept waiting either") {
  pc pc;
  pc.controller.mute = {7};
  pc.host.mute = {channel_message_type::unload};
  sim::machine vm(pc.host);
  hv::storvsc controller(vm);
  CHECK_EQ(vm.run(swallow(vm, controller), controller), 1);
  CHECK(vm.trouble() != nullptr);
  CHECK(pc.took() < 11.5);
}

TEST_CASE("guest: one silent device does not keep the memory of a host that still answers") {
  pc pc;
  pc.controller.mute = {7};
  sim::machine vm(pc.host);
  {
    hv::storvsc controller(vm);
    CHECK_EQ(vm.run(swallow(vm, controller), controller), 1);
  }
  CHECK(pc.took() < 10.5);
  CHECK_EQ(vm.pages_out(), 0);
}

TEST_CASE("guest: a silent bus, clock and device each have their name") {
  {
    pc pc;
    pc.host.mute = {channel_message_type::initiate_contact};
    sim::machine vm(pc.host);
    CHECK_EQ(caught([&] { (void)vm.run(answer(1)); }).text, said(hv::guest_error::bus_silent));
    CHECK(pc.took() < 10.5);
  }
  {
    pc pc;
    pc.time.silent = true;
    sim::machine vm(pc.host);
    CHECK_EQ(caught([&] { (void)vm.run(ask_time(vm)); }).text, said(hv::guest_error::clock_silent));
  }
  {
    pc pc;
    pc.controller.hold = true; // it starts, and answers no command
    sim::machine vm(pc.host);
    hv::storvsc controller(vm);
    CHECK_EQ(caught([&] { (void)vm.run(use_disk(vm, controller), controller); }).text,
             said(hv::guest_error::disk_silent));
  }
}

TEST_CASE("guest: a disk that answers nothing is given up after the time that was asked for") {
  double took[2];
  for (const int limit : {1, 10}) {
    pc pc;
    pc.controller.hold = true;
    sim::machine vm(pc.host);
    hv::storvsc controller(vm);
    const auto open = [](hv::guest& at, hv::storvsc& it, int seconds_each) -> vtr::task<void> {
      co_await start(at, it, {.request_timeout = seconds(seconds_each)});
      hv::storvsc_disk disk(it, {.lun = 0});
      co_await disk.open(at);
    };
    CHECK_EQ(caught([&] { vm.run(open(vm, controller, limit), controller); }).text,
             said(hv::guest_error::disk_silent));
    took[limit == 10] = pc.took();
  }
  CHECK(took[1] >= took[0] + 9);
}

TEST_CASE("guest: what the host does not offer") {
  sim::hypervisor hypervisor;
  sim::virtual_loop clock;
  sim::vmbus_host host(hypervisor, clock);
  sim::machine vm(host);
  hv::storvsc controller(vm);
  const left_with none = caught([&] { vm.run(start(vm, controller), controller); });
  CHECK_EQ(none.text, said(hv::guest_error::no_controller));
  CHECK(none.code == vtr::errc::not_connected);
  CHECK_EQ(caught([&] { (void)vm.run(ask_time(vm)); }).text, said(hv::guest_error::no_clock));
  host.absent = true;
  CHECK_EQ(caught([&] { (void)vm.run(answer(1)); }).text,
           std::string(hv::describe(hv::error::no_vmbus)));
}

TEST_CASE("guest: no memory to share is said at once") {
  pc pc;
  sim::machine vm(pc.host);
  hv::storvsc controller(vm);
  vm.no_memory = true;
  const left_with got = caught([&] { vm.run(start(vm, controller), controller); });
  CHECK_EQ(got.text, said(hv::guest_error::no_memory));
  CHECK(got.space);
  CHECK_EQ(caught([&] { (void)vm.run(ask_time(vm)); }).text, said(hv::guest_error::no_memory));
}

TEST_CASE("guest: the time is asked for once, and counts on") {
  pc pc;
  sim::machine vm(pc.host);
  const hv::host_time first = vm.run(ask_time(vm));
  pc.clock.follow(pc.clock.now() + seconds(60));
  const hv::host_time second = vm.run(ask_time(vm));
  CHECK_EQ(second.unix_ns, first.unix_ns);
  CHECK_EQ(pc.time.opened, 1);
  CHECK(first.unix_ns_at(vm.loop().now()) - first.unix_ns >= 60'000'000'000);
}

TEST_CASE("guest: rings of another size") {
  pc pc;
  sim::machine vm(pc.host);
  hv::storvsc controller(vm);
  std::uint32_t out_pages = 0;
  const auto look = [](hv::guest& at, hv::storvsc& it, sim::vmbus_host& host,
                       sim::host_device& device, std::uint32_t& out) -> vtr::task<void> {
    co_await start(at, it, {.ring_pages = 4});
    out = host.channel_of(device)->in_page; // the other ring begins after it
  };
  vm.run(look(vm, controller, pc.host, pc.controller.device, out_pages), controller);
  CHECK_EQ(out_pages, 4u);
  CHECK(hv::storvsc_options{.ring_pages = 2}.valid());
  CHECK(!hv::storvsc_options{.ring_pages = 1}.valid());
  CHECK(!hv::storvsc_options{.request_timeout = {}}.valid());
}

TEST_CASE("guest: a text for each code") {
  for (int code = 1; code <= static_cast<int>(hv::guest_error::adapter_unplugged); ++code)
    CHECK(std::string(hv::describe(static_cast<hv::guest_error>(code))).find("unknown") ==
          std::string::npos);
}
