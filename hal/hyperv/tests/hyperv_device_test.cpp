// What becomes of a device that is made or destroyed at each time of its machine's life
// (device.hpp), on the simulated host.
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include <vtr/hyperv/device.hpp>
#include <vtr/hyperv/disk_controller.hpp>
#include <vtr/hyperv/guest.hpp>
#include <vtr/hyperv/testing/machine.hpp>
#include <vtr/hyperv/testing/storvsp_model.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace {

namespace hv = vtr::hyperv;
namespace sim = vtr::hyperv::testing;
using vtr::testing::panics;
using vtr::time::seconds;

struct pc {
  sim::hypervisor hypervisor;
  sim::virtual_loop clock;
  sim::vmbus_host host{hypervisor, clock};
  sim::storvsp controller{host};
  sim::scsi_disk disk;

  pc() {
    host.add(controller.device);
    controller.attach(disk, 0);
  }
  ~pc() {
    for (const std::string& each : host.violations)
      CHECK_EQ(each, std::string("no violation"));
  }
};

// A device that writes down what its machine asks of it, under its letter.
class noted final : public hv::device {
public:
  noted(hv::guest& vm, std::string& out, char name) noexcept
      : device(vm), out_(&out), name_(name) {}
  void (*on_poll)(void*) = nullptr; // once
  void* with = nullptr;
  vtr::time::duration stop_takes{};

private:
  bool poll_device() noexcept override {
    if (on_poll == nullptr)
      return false;
    *out_ += name_;
    std::exchange(on_poll, nullptr)(with); // may destroy it
    return true;
  }
  vtr::task<void> give_back() override {
    *out_ += name_;
    if (stop_takes.ns != 0)
      (void)co_await vm_->loop().sleep_for(stop_takes);
  }

  std::string* out_;
  char name_;
};

vtr::task<void> nothing() { co_return; }
vtr::task<void> wait(hv::guest& vm, vtr::time::duration span) {
  (void)co_await vm.loop().sleep_for(span);
}

} // namespace

TEST_CASE("device: each is stopped before the program, after it and after the leave, in order") {
  pc pc;
  sim::machine vm(pc.host);
  std::string out;
  const noted a(vm, out, 'a');
  {
    const noted b(vm, out, 'b'), c(vm, out, 'c');
    vm.run(nothing());
    CHECK_EQ(out, std::string("abcabcabc"));
  }
  out.clear();
  const noted d(vm, out, 'd'); // in the place of two that are gone
  vm.run(nothing());
  CHECK_EQ(out, std::string("adadad"));
}

TEST_CASE("device: one that is destroyed while the machine polls costs none of the others its "
          "turn") {
  // Itself, the next one, and all that come after it.
  for (const std::string gone : {"a", "b", "bc"}) {
    pc pc;
    sim::machine vm(pc.host);
    std::string out;
    struct set {
      std::optional<noted> of[3];
      const std::string* gone;
    } devices{.of = {}, .gone = &gone};
    for (int i = 0; i < 3; ++i) {
      devices.of[i].emplace(vm, out, static_cast<char>('a' + i));
      devices.of[i]->with = &devices;
      devices.of[i]->on_poll = [](void*) {};
    }
    devices.of[0]->on_poll = [](void* all) {
      set& it = *static_cast<set*>(all);
      for (const char each : *it.gone)
        it.of[each - 'a'].reset();
    };
    CHECK(vm.poll());
    CHECK_EQ(out, std::string(gone == "a" ? "abc" : gone == "b" ? "ac" : "a"));
  }
}

TEST_CASE("device: a machine that is destroyed before its device says so") {
  CHECK(panics([] {
    pc pc;
    std::optional<sim::machine> vm(std::in_place, pc.host);
    const hv::disk_controller controller(*vm);
    vm.reset();
  }));
  pc pc;
  std::optional<sim::machine> vm(std::in_place, pc.host);
  {
    const hv::disk_controller controller(*vm);
  }
  vm.reset(); // and after it is well
}

TEST_CASE("device: one that is destroyed while run() waits for its stop says so") {
  const auto destroy_after = [](double when) {
    pc pc;
    sim::machine vm(pc.host);
    std::string out;
    std::optional<noted> slow(std::in_place, vm, out, 's');
    slow->stop_takes = seconds(2); // before the program, after it, and after the leave
    pc.clock.after(vtr::time::duration{static_cast<std::int64_t>(when * 1e9)},
                   [&] { slow.reset(); });
    vm.run(wait(vm, seconds(2)));
  };
  CHECK(panics([&] { destroy_after(1); }));
  CHECK(panics([&] { destroy_after(5); }));
  CHECK(panics([&] { destroy_after(7); }));
  destroy_after(3); // the program runs, and the device has no work of its own
}

TEST_CASE("device: one that is made in the program and goes with it leaves its memory to the "
          "bus until the leave") {
  pc pc;
  sim::machine vm(pc.host);
  const auto use = [](sim::machine& at) -> vtr::task<int> {
    hv::disk_controller controller(at);
    co_await controller.start();
    hv::storvsc_disk disk(controller, {.lun = 0});
    co_await disk.open(at);
    co_return at.pages_out();
  };
  CHECK(vm.run(use(vm)) > 0);
  CHECK_EQ(vm.pages_out(), 0);
  CHECK(vm.trouble() == nullptr);
  CHECK(vm.run(use(vm)) > 0); // and again
  CHECK_EQ(vm.pages_out(), 0);
}

TEST_CASE("device: one that is made in the program and outlives it is stopped with the others") {
  pc pc;
  sim::machine vm(pc.host);
  std::unique_ptr<hv::disk_controller> kept;
  const auto make = [](hv::guest& at,
                       std::unique_ptr<hv::disk_controller>& out) -> vtr::task<void> {
    out = std::make_unique<hv::disk_controller>(at);
    co_await out->start();
  };
  vm.run(make(vm, kept));
  CHECK(!kept->running());
  CHECK_EQ(vm.pages_out(), 0);
  const auto again = [](hv::disk_controller& it) -> vtr::task<bool> {
    co_await it.start();
    co_return it.running();
  };
  CHECK(vm.run(again(*kept)));
}

TEST_CASE("device: the frames of a last stop are taken as a controller starts") {
  // The host forgets the controller's rings only as the bus is left: its stop before that is in
  // vain, and the one after it needs the frame that was taken at the start.
  pc pc;
  pc.host.mute = {hv::channel_message_type::gpadl_teardown};
  sim::machine vm(pc.host);
  std::unique_ptr<hv::disk_controller> kept;
  const auto make = [](hv::guest& at,
                       std::unique_ptr<hv::disk_controller>& out) -> vtr::task<void> {
    out = std::make_unique<hv::disk_controller>(at);
    co_await out->start();
  };
  vm.run(make(vm, kept));
  CHECK_EQ(vm.pages_out(), 0);
  CHECK(vm.trouble() == nullptr);

  // A program that fails has only that one.
  kept.reset();
  pc.host.mute.clear();
  const auto fail = [](vtr::task<void> first) -> vtr::task<void> {
    co_await std::move(first);
    throw std::runtime_error("the program's own");
  };
  bool failed = false;
  try {
    vm.run(fail(make(vm, kept)));
  } catch (const std::runtime_error&) {
    failed = true;
  }
  CHECK(failed);
  CHECK(!kept->running());
  CHECK_EQ(vm.pages_out(), 0);
}
