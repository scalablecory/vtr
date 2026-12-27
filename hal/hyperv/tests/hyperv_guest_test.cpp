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

TEST_CASE("guest: the program's failure wins over the leave's, which is thrown alone") {
  pc pc;
  pc.host.mute = {channel_message_type::unload};
  {
    sim::machine vm(pc.host);
    CHECK_EQ(caught([&] { (void)vm.run(fail_own()); }).text, std::string("the program's own"));
    CHECK(pc.took() > 99); // nothing said before that the host is silent: it may flush its disks
  }
  pc.start = pc.clock.now();
  sim::machine vm(pc.host);
  const left_with got = caught([&] { (void)vm.run(answer(1)); });
  CHECK_EQ(got.text, said(hv::guest_error::memory_kept));
  CHECK(got.io);
  CHECK(got.code == vtr::errc::timed_out);
}

TEST_CASE("guest: a machine whose leave was not answered says so when it joins again") {
  pc pc;
  pc.host.mute = {channel_message_type::unload};
  sim::machine vm(pc.host);
  (void)caught([&] { (void)vm.run(answer(1)); });
  CHECK_EQ(caught([&] { (void)vm.run(answer(1)); }).text,
           std::string(hv::describe(hv::error::bus_connected)));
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
  CHECK_EQ(caught([&] { (void)vm.run(swallow(vm, controller), controller); }).text,
           said(hv::guest_error::memory_kept));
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
  vm.run(start(vm, controller, {.ring_pages = 4}), controller);
  CHECK(hv::storvsc_options{.ring_pages = 2}.valid());
  CHECK(!hv::storvsc_options{.ring_pages = 1}.valid());
  CHECK(!hv::storvsc_options{.request_timeout = {}}.valid());
}

TEST_CASE("guest: a text for each code") {
  for (int code = 1; code <= static_cast<int>(hv::guest_error::adapter_unplugged); ++code)
    CHECK(std::string(hv::describe(static_cast<hv::guest_error>(code))).find("unknown") ==
          std::string::npos);
}
