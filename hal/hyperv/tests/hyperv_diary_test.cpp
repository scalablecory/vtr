// The usage guide's diary (examples/boot_diary.hpp) started twice while the machine stays on, as
// the image of platforms/x86_64-uefi/demo/guides_hyperv_demo.cpp does when it finds no second
// disk. The host tells the time once in five seconds, whoever asks (time_sync_model.hpp).
#include "../examples/simulated_pc.hpp"

#include <cstdint>
#include <string>
#include <vector>
#include <vtr/testing/testing.hpp>

namespace {

constexpr std::int64_t noon = 1'797'000'000; // the simulated host's, when its clock says 0

std::vector<std::int64_t> said; // the times the diary told, with those before them
void say(std::int64_t now, std::int64_t before) {
  said.push_back(now);
  said.push_back(before);
}

struct outcome {
  std::string first, second;
  vtr::time::duration took{};
};
outcome seen;

vtr::task<void> keep(vm_devices& vm, unsigned unit, std::string& out) {
  try {
    const char* problem = co_await write_diary(vm, {.lun = static_cast<std::uint8_t>(unit)}, &say);
    out = problem != nullptr ? problem : "written";
  } catch (const vtr::failure& failed) {
    out = std::string("thrown: ") + failed.what();
  }
}
vtr::task<void> two_starts(vm_devices& vm) {
  const vtr::time::instant start = vm.loop.now();
  co_await keep(vm, 5, seen.first); // no disk there
  co_await keep(vm, 1, seen.second);
  seen.took = vm.loop.now() - start;
}

} // namespace

TEST_CASE("diary: a second start in one boot writes it, without a wait for the time") {
  said.clear();
  seen = {};
  simulated_pc pc("switched");
  pc.run(two_starts);
  CHECK_EQ(seen.first, std::string(hv::describe(hv::storvsc_error::no_disk)));
  CHECK_EQ(seen.second, std::string("written"));
  CHECK(seen.took < vtr::time::seconds(1));
  CHECK_EQ(pc.time.opened, 1);
  REQUIRE(said.size() == 2);
  CHECK(said[0] >= noon);
  CHECK(said[0] <= noon + 1);
  CHECK_EQ(said[1], std::int64_t{0});
}
