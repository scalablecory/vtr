// The usage guide's diary (examples/boot_diary.hpp) started twice while the machine stays on, as
// the image of platforms/x86_64-uefi/demo/guides_hyperv_demo.cpp does when it finds no second
// disk. The host tells the time once in five seconds, whoever asks (time_sync_model.hpp).
#include "../examples/boot_diary.hpp"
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

std::string keep(hv::testing::machine& vm, std::uint8_t unit) {
  hv::storvsc controller(vm);
  try {
    return vm.run(write_diary(vm, controller, {.lun = unit}, &say), controller) ? "written"
                                                                                : "left alone";
  } catch (const vtr::failure& failed) {
    return failed.what();
  }
}

} // namespace

TEST_CASE("diary: a second start in one boot writes it, without a wait for the time") {
  said.clear();
  simulated_pc pc("switched");
  hv::testing::machine vm(pc.host);
  const vtr::time::instant start = pc.clock.now();
  CHECK_EQ(keep(vm, 5), std::string(hv::describe(hv::storvsc_error::no_disk)));
  CHECK_EQ(keep(vm, 1), std::string("written"));
  CHECK(pc.clock.now() - start < vtr::time::seconds(1));
  CHECK_EQ(pc.time.opened, 1);
  REQUIRE(said.size() == 2);
  CHECK(said[0] >= noon);
  CHECK(said[0] <= noon + 1);
  CHECK_EQ(said[1], std::int64_t{0});
  CHECK(pc.host.violations.empty());
  CHECK_EQ(vm.pages_out(), 0);
}

TEST_CASE("diary: a disk without the word is left as it was") {
  simulated_pc pc("somebody");
  hv::testing::machine vm(pc.host);
  const auto before = pc.disk.stable;
  CHECK_EQ(keep(vm, 1), std::string("left alone"));
  CHECK(pc.disk.stable == before);
}
