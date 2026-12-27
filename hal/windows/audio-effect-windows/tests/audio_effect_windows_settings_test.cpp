// The settings for a program (vtr/audio_effect/settings.hpp) and the engine for tests
// (vtr/audio_effect/testing/engine.hpp), against each other: what a program saves, an effect in
// a DLL and one in this program play.
#include "../examples/night.hpp"
#include <vtr/audio_effect/settings.hpp>
#include <vtr/audio_effect/testing/engine.hpp>
#include <vtr/testing/testing.hpp>
// Behind vtr's, as it includes windows.h:
#include "../src/store.hpp"
#include "../src/testing_fakes.hpp"
#include <psapi.h>
// Above, the order counts.
#include <atomic>
#include <cmath>
#include <limits>
#include <string>
#include <thread>
#include <vector>

VTR_AUDIO_EFFECT(night)

namespace {
namespace audio = vtr::audio;
namespace fx = vtr::audio_effect;
using fx::testing::engine_error;
constexpr double no_number = std::numeric_limits<double>::quiet_NaN();
const GUID id = fx::windows::guid_of(fx::host::id_of<night>());

struct fixture {
  fx::testing::fake_store store;
  fx::settings<night> settings{store};
  PROPVARIANT value(DWORD key) const { return store.value({id, key}); }
};
// What a call throws: its kind by a number of this test's, and its code.
enum class kind { none, state_conflict, io_failure, invalid_argument, other };
template <class Code>
struct thrown {
  kind what = kind::none;
  bool is = false; // with the code that was asked for
};
template <class Code, class Call>
thrown<Code> failure_of(Code code, const Call& call) {
  try {
    call();
  } catch (const vtr::state_conflict& e) {
    return {kind::state_conflict, e.is(code)};
  } catch (const vtr::io_failure& e) {
    return {kind::io_failure, e.is(code)};
  } catch (const vtr::invalid_argument& e) {
    return {kind::invalid_argument, e.is(code)};
  } catch (...) {
    return {kind::other};
  }
  return {};
}
audio::form stereo(double rate) { return {.rate = rate, .channels = 2}; }
std::vector<float> tone() {
  std::vector<float> made(960);
  for (std::size_t i = 0; i < made.size(); ++i)
    made[i] = 0.5F * std::sin(0.13F * static_cast<float>(i / 2));
  return made;
}
float loudest(fx::testing::engine& engine) {
  float most = 0;
  for (int i = 0; i < 100; ++i) {
    auto block = tone();
    engine.process(block);
    most = 0;
    for (const float x : block)
      most = std::fmax(most, std::fabs(x));
  }
  return most;
}
} // namespace

TEST_CASE("settings: an empty store is the effect as it is at first") {
  fixture f;
  const night now = f.settings.load();
  CHECK_EQ(now.hold, 12.0);
  CHECK(now.less_bass);
  CHECK_EQ(f.settings.strength(), 1.0);
  CHECK(f.settings.is_on());
}

TEST_CASE("settings: each is kept beside the others, under its number and as its type") {
  fixture f;
  f.settings.save({.hold = 18, .less_bass = false});
  CHECK(f.value(fx::windows::strength_key).vt == VT_EMPTY);
  CHECK(f.value(fx::windows::on_key).vt == VT_EMPTY);
  CHECK(f.value(4).vt == VT_R8);
  CHECK_EQ(f.value(4).dblVal, 18.0);
  CHECK(f.value(5).vt == VT_BOOL);
  CHECK(f.value(5).boolVal == VARIANT_FALSE);
  f.settings.set_strength(0.25);
  CHECK(f.value(3).vt == VT_R8);
  CHECK_EQ(f.value(3).dblVal, 0.25);
  f.settings.turn_off();
  CHECK(f.value(2).vt == VT_BOOL);
  CHECK(!f.settings.is_on());
  CHECK_EQ(f.settings.strength(), 0.25); // off does not change it
  const night now = f.settings.load();
  CHECK_EQ(now.hold, 18.0);
  CHECK(!now.less_bass);
  f.settings.turn_on();
  CHECK(f.settings.is_on());
  CHECK(f.value(2).boolVal == VARIANT_TRUE);
  CHECK_EQ(f.store.open.load(), 0);
}

TEST_CASE("settings: beyond a stop is saved at the stop, and one found there counts for nothing") {
  fixture f;
  f.settings.save({.hold = 99});
  CHECK_EQ(f.value(4).dblVal, 24.0);
  f.settings.save({.hold = no_number});
  CHECK_EQ(f.value(4).dblVal, 12.0);
  f.settings.set_strength(-3);
  CHECK_EQ(f.value(3).dblVal, 0.0);
  f.settings.set_strength(1.5);
  CHECK_EQ(f.value(3).dblVal, 1.0);
  // What another program put there: from the first number outside of the stops on.
  PROPVARIANT value{};
  value.vt = VT_R8;
  const auto found = [&](double hold, double strength) {
    value.dblVal = hold;
    f.store.store({{{id, 4}, value}});
    value.dblVal = strength;
    f.store.store({{{id, 3}, value}});
    return std::pair(f.settings.load().hold, f.settings.strength());
  };
  CHECK(found(0, 0) == std::pair(0.0, 0.0));
  CHECK(found(24, 0.5) == std::pair(24.0, 0.5));
  CHECK(found(std::nextafter(0.0, -1.0), std::nextafter(0.0, -1.0)) == std::pair(12.0, 1.0));
  CHECK(found(std::nextafter(24.0, 25.0), 17) == std::pair(12.0, 1.0));
  CHECK(found(no_number, no_number) == std::pair(12.0, 1.0));
}

TEST_CASE("settings: a program without the right to write is told, and still reads") {
  fixture f;
  f.settings.set_strength(0.5);
  f.store.read_only = true;
  const auto no = fx::settings_error::no_right;
  for (const auto& got : {failure_of(no, [&] { f.settings.save({}); }),
                          failure_of(no, [&] { f.settings.set_strength(1); }),
                          failure_of(no, [&] { f.settings.turn_off(); })}) {
    CHECK(got.what == kind::state_conflict);
    CHECK(got.is);
  }
  CHECK_EQ(f.settings.strength(), 0.5);
  // Or it is refused later, with the first value.
  f.store.read_only = false;
  f.store.unwritable = 3;
  CHECK(failure_of(no, [&] { f.settings.set_strength(1); }).is);
  CHECK_EQ(f.store.open.load(), 0);
}

TEST_CASE("settings: a store that does not work is a failure, and nothing is half saved") {
  fixture f;
  f.settings.save({.hold = 6});
  const auto broken = fx::settings_error::store;
  const auto reads = [&] { (void)f.settings.load(); };
  f.store.closed = true;
  CHECK(failure_of(broken, reads).what == kind::io_failure);
  CHECK(failure_of(broken, [&] { f.settings.save({}); }).is);
  f.store.closed = false;
  for (const DWORD key : {2u, 3u, 4u, 5u}) {
    f.store.unreadable = key;
    CHECK(failure_of(broken, reads).is);
  }
  f.store.unreadable = 0;
  f.store.unwritable = 5; // the second of two
  CHECK(failure_of(fx::settings_error::no_right, [&] { f.settings.save({.hold = 20}); }).is);
  f.store.unwritable = 0;
  f.store.full = true;
  CHECK(failure_of(broken, [&] { f.settings.save({.hold = 20}); }).is);
  f.store.full = false;
  CHECK_EQ(f.settings.load().hold, 6.0);
  CHECK_EQ(f.store.open.load(), 0);
}

TEST_CASE("settings: they hold the store for as long as they live") {
  fx::testing::fake_store store;
  {
    const fx::settings<night> settings(store);
    CHECK_EQ(store.count.load(), 2u);
  }
  CHECK_EQ(store.count.load(), 1u);
}

TEST_CASE("settings: the errors have their words and their class") {
  using fx::settings_error;
  CHECK(domain_of(settings_error::store)
            .describe(static_cast<std::uint16_t>(settings_error::store)) ==
        describe(settings_error::store));
  CHECK(std::string(describe(settings_error::no_right)).find("may not") != std::string::npos);
  CHECK(std::string(describe(static_cast<settings_error>(9))) == "unknown error");
  CHECK(to_errc(settings_error::no_right) == vtr::errc::read_only);
  CHECK(to_errc(settings_error::store) == vtr::errc::io_failure);
  CHECK(std::string(describe(engine_error::no_dll)).find("DLL") != std::string::npos);
  CHECK(std::string(describe(engine_error::no_effect)).find("no audio") != std::string::npos);
  CHECK(std::string(describe(engine_error::refused)).find("refused") != std::string::npos);
  CHECK(std::string(describe(static_cast<engine_error>(9))) == "unknown error");
  CHECK(to_errc(engine_error::no_dll) == vtr::errc::not_found);
  CHECK(to_errc(engine_error::refused) == vtr::errc::unsupported);
}

TEST_CASE("engine: a DLL plays what the same effect in this program plays") {
  fx::testing::engine dll("night.dll", night::about.id), here;
  dll.start(stereo(48000));
  here.start(stereo(48000));
  for (int i = 0; i < 20; ++i) {
    auto a = tone(), b = a;
    CHECK(!dll.process(a));
    CHECK(!here.process(b));
    CHECK(a == b);
  }
  CHECK(dll.delay_ms() > 1.5);
  CHECK(dll.delay_ms() < 2);
  CHECK_EQ(dll.delay_ms(), here.delay_ms());
  // Until its tail is over, silence is not silent.
  std::vector<float> block(960);
  CHECK(!dll.process(block, true));
  int blocks = 0;
  while (!dll.process(block, true) && blocks < 10000)
    ++blocks;
  CHECK(blocks < 10000);
}

TEST_CASE("engine: what a program saves is heard, and Windows' switch is seen by the program") {
  fx::testing::engine engine("night.dll", night::about.id);
  fx::settings<night> settings(engine.store());
  engine.start(stereo(48000));
  const float first = loudest(engine);
  settings.save({.hold = 24});
  const float softer = loudest(engine);
  CHECK(softer < 0.7F * first);
  settings.turn_off();
  CHECK(!engine.shown_on());
  CHECK(engine.can_switch());
  CHECK(std::fabs(loudest(engine) - 0.5F) < 0.001F);
  engine.switch_to(true);
  CHECK(settings.is_on());
  CHECK(engine.shown_on());
  CHECK(std::fabs(loudest(engine) - softer) < 0.001F);
  settings.set_strength(0);
  CHECK(engine.shown_on()); // at no strength it is still on
  CHECK(std::fabs(loudest(engine) - 0.5F) < 0.001F);
}

TEST_CASE("engine: an effect that leaves no room by itself answers nothing and keeps nothing") {
  fx::testing::engine engine("night.dll", night::about.id);
  fx::settings<night> settings(engine.store());
  engine.start(stereo(8000), 8000);
  for (int second = 0; second < 70; ++second) {
    std::vector<float> loud(16000, 0.9F);
    engine.process(loud);
  }
  CHECK(settings.ask_room().empty());
  engine.stop();
  CHECK(!settings.needed());
  PROPVARIANT kept{};
  fx::windows::reference<IPropertyStore> store;
  REQUIRE(engine.store().OpenUserPropertyStore(STGM_READ, store.out()) == S_OK);
  REQUIRE(store->GetValue({id, fx::windows::needed_key}, &kept) == S_OK);
  CHECK(kept.vt == VT_EMPTY);
}

TEST_CASE("engine: settings outlive a sound, and hold from the next one's beginning") {
  fx::testing::engine engine;
  fx::settings<night> settings(engine.store());
  settings.turn_off(); // before any sound
  engine.start(stereo(44100), 480);
  auto block = tone();
  engine.process(block);
  // Off, it is the sound itself, late by the limiter's look ahead.
  const auto in = tone();
  const auto late = static_cast<std::size_t>(std::lround(engine.delay_ms() * 44.1));
  std::size_t wrong = 0;
  for (std::size_t i = 2 * late; i < block.size(); ++i)
    wrong += block[i] != in[i - 2 * late];
  CHECK_EQ(wrong, 0u);
  engine.stop();
  engine.stop();
  engine.start(stereo(96000)); // without a stop before
  engine.start({.rate = 48000, .channels = 6});
  std::vector<float> surround(6 * 100, 0.25F);
  CHECK(!engine.process(surround));
}

TEST_CASE("engine: 16 channels pass, the effect shows as off, and its log says why") {
  fx::testing::engine engine;
  CHECK(engine.shown_on());
  engine.start({.rate = 48000, .channels = 16});
  CHECK(!engine.shown_on());
  CHECK(!engine.can_switch());
  std::vector<float> block(1600, 0.75F);
  CHECK(!engine.process(block));
  CHECK(block == std::vector<float>(1600, 0.75F));
  CHECK(engine.process(block, true));
  bool said = false;
  for (const auto& line : engine.log())
    said = said || (line.starts_with("Night: ") && line.find("16") != std::string::npos);
  CHECK(said);
}

TEST_CASE("engine: while a sound plays, the DLL's code cannot be paged out") {
  fx::testing::engine engine("night.dll", night::about.id);
  const auto locked = [] {
    PSAPI_WORKING_SET_EX_INFORMATION page{};
    page.VirtualAddress = reinterpret_cast<void*>(
        GetProcAddress(GetModuleHandleW(L"night.dll"), "DllGetClassObject"));
    REQUIRE(page.VirtualAddress != nullptr);
    // So that the page is there at all.
    (void)*static_cast<const volatile unsigned char*>(page.VirtualAddress);
    REQUIRE(K32QueryWorkingSetEx(GetCurrentProcess(), &page, sizeof(page)) != 0);
    return page.VirtualAttributes.Locked != 0;
  };
  CHECK(!locked());
  engine.start(stereo(48000));
  CHECK(locked());
  bool refused = false; // also a part that this page is not of
  for (const auto& line : engine.log())
    refused = refused || line.find("paged out") != std::string::npos;
  CHECK(!refused);
  engine.stop();
  CHECK(!locked());
}

TEST_CASE("engine: a missing DLL, one without an effect, and another effect's id are told") {
  const auto load = [](const char* dll, const char* whose) {
    return [=] { const fx::testing::engine engine(dll, whose); };
  };
  auto got = failure_of(engine_error::no_dll, load("no_such.dll", night::about.id));
  CHECK(got.what == kind::invalid_argument);
  CHECK(got.is);
  CHECK(failure_of(engine_error::no_effect, load("version.dll", night::about.id)).is);
  CHECK(
      failure_of(engine_error::no_effect, load("night.dll", "00000000-0000-0000-0000-000000000001"))
          .is);
  CHECK(failure_of(engine_error::no_effect, load("night.dll", "night")).is);
  got = failure_of(engine_error::refused, [] {
    fx::testing::engine engine;
    engine.start({.rate = 48000, .channels = 0});
  });
  CHECK(got.what == kind::state_conflict);
  CHECK(got.is);
}

TEST_CASE("engine: a DLL with a manifest inside is refused, and vtr_audio_effect makes none") {
  const auto resources = [](const char* dll) { // of the finished file, without running it
    const HMODULE file = LoadLibraryExA(dll, nullptr, LOAD_LIBRARY_AS_DATAFILE);
    REQUIRE(file != nullptr);
    unsigned kinds = 0;
    EnumResourceTypesA(
        file,
        [](HMODULE, LPSTR, LONG_PTR to) -> BOOL {
          ++*reinterpret_cast<unsigned*>(to);
          return TRUE;
        },
        reinterpret_cast<LONG_PTR>(&kinds));
    FreeLibrary(file);
    return kinds;
  };
  CHECK_EQ(resources("night.dll"), 0u);
  CHECK_EQ(resources("night_with_manifest.dll"), 1u);
  const auto got = failure_of(engine_error::manifest, [] {
    const fx::testing::engine engine("night_with_manifest.dll", night::about.id);
  });
  CHECK(got.what == kind::invalid_argument);
  CHECK(got.is);
}

TEST_CASE("engine: another thread may turn while blocks are processed, without the watch") {
  fx::testing::engine engine("night.dll", night::about.id);
  engine.watch(false);
  engine.start(stereo(48000));
  std::atomic<bool> done{false};
  std::thread hand([&] {
    fx::settings<night> settings(engine.store());
    for (int i = 0; i < 500; ++i) {
      settings.save({.hold = i % 25 * 1.0, .less_bass = i % 2 == 0});
      settings.set_strength(i % 10 * 0.1);
    }
    settings.save({.hold = 24});
    settings.set_strength(1);
    done = true;
  });
  float most = 0;
  while (!done)
    most = std::fmax(most, loudest(engine));
  hand.join();
  CHECK(most <= 1.0F);
  fx::testing::engine other("night.dll", night::about.id);
  fx::settings<night>(other.store()).save({.hold = 24});
  other.start(stereo(48000));
  CHECK(std::fabs(loudest(engine) - loudest(other)) < 0.001F);
}
