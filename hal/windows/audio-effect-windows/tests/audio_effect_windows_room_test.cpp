// How much room an effect leaves: a program asks, each effect that plays on the output answers,
// and what the sound needed is kept for the next one (decision 0264 item 7).
#include <vtr/audio/room.hpp>
#include <vtr/audio_effect/effect.hpp>
#include <vtr/audio_effect/settings.hpp>
#include <vtr/testing/testing.hpp>
// Behind vtr's, as they include windows.h:
#include "../src/effect_object.hpp"
#include "../src/testing_engine.hpp"
// Above, the order counts.
#include <atomic>
#include <cmath>
#include <functional>
#include <future>
#include <limits>
#include <memory>
#include <string_view>
#include <thread>
#include <vector>

namespace {
namespace audio = vtr::audio;
namespace fx = vtr::audio_effect;
namespace fake = vtr::audio_effect::testing;
using fx::windows::reference;

// 9 dB of bass, and room for it.
struct roomy {
  static constexpr fx::about about{
      .id = "0123abcd-4567-89ef-0011-223344556679", .name = "Roomy", .maker = "Tests"};
  double bass = 9;
  audio::way room = audio::way::full;
  static constexpr auto knobs =
      fx::knobs(&roomy::bass, "bass", 0, 12, fx::choice<&roomy::room>("room", audio::way_names));
  auto effects() const {
    return std::tuple{audio::with_room(audio::low_shelf(audio::hertz(400), audio::decibels(bass)),
                                       audio::chosen{room}, audio::limited_behind{})};
  }
};
const GUID id = fx::windows::guid_of(fx::host::id_of<roomy>());
constexpr double no_number = std::numeric_limits<double>::quiet_NaN();

// One output with a log, and the settings of the effect there.
struct computer {
  fake::fake_device device{id};
  fake::fake_devices devices{device};
  fake::fake_log log;
  fake::fake_services services{log};
  fx::settings<roomy> settings{device.store};

  PROPVARIANT kept(DWORD key) const { return device.store.value({id, key}); }
  void keep(double needed) {
    PROPVARIANT value{};
    value.vt = VT_R8;
    value.dblVal = needed;
    device.store.store({{{id, fx::windows::needed_key}, value}});
  }
  bool logged(std::string_view what) {
    for (const auto& line : log.lines())
      if (line.find(what) != std::string::npos)
        return true;
    return false;
  }
};

// One sound that goes through an effect of its own on the output: 8000 Hz, stereo.
class stream {
public:
  explicit stream(computer& on) {
    reference<IClassFactory> factory;
    REQUIRE(DllGetClassObject(id, __uuidof(IClassFactory), factory.any()) == S_OK);
    REQUIRE(factory->CreateInstance(nullptr, __uuidof(IAudioProcessingObject), apo.any()) == S_OK);
    REQUIRE(apo->QueryInterface(__uuidof(IAudioProcessingObjectRT), rt.any()) == S_OK);
    REQUIRE(apo->QueryInterface(__uuidof(IAudioProcessingObjectConfiguration),
                                configuration.any()) == S_OK);
    REQUIRE(apo->QueryInterface(__uuidof(IAudioProcessingObjectNotifications),
                                notifications.any()) == S_OK);
    APOInitSystemEffects3 how{};
    how.APOInit = {.cbSize = sizeof how, .clsid = id};
    how.pServiceProvider = &on.services;
    how.pDeviceCollection = &on.devices;
    how.nSoftwareIoDeviceInCollection = fake::fake_devices::software_place;
    REQUIRE(apo->Initialize(sizeof how, reinterpret_cast<BYTE*>(&how)) == S_OK);
  }
  HRESULT begin() {
    fx::windows::float_media_type format({.rate = 8000, .channels = 2, .float32 = true});
    APO_CONNECTION_DESCRIPTOR from{APO_CONNECTION_BUFFER_TYPE_EXTERNAL, 0, 800, &format,
                                   APO_CONNECTION_DESCRIPTOR_SIGNATURE};
    APO_CONNECTION_DESCRIPTOR to = from, *in = &from, *out = &to;
    return configuration->LockForProcess(1, &in, 1, &out);
  }
  HRESULT end() { return configuration->UnlockForProcess(); }
  // A deep tone that needs `more` dB of room under 9 dB of bass.
  void play(double seconds, double more) {
    static fake::import_watch watch(GetModuleHandleW(nullptr));
    const double size = std::pow(10, (more - 9) / 20);
    for (int block = 0; block < static_cast<int>(seconds * 10); ++block) {
      std::vector<float> sound(1600);
      for (std::size_t i = 0; i < sound.size(); ++i, at_ += i % 2 == 0)
        sound[i] = static_cast<float>(size * std::sin(6.283185307179586 * 40 / 8000 * double(at_)));
      APO_CONNECTION_PROPERTY from{reinterpret_cast<UINT_PTR>(sound.data()), 800, BUFFER_VALID,
                                   APO_CONNECTION_PROPERTY_SIGNATURE};
      APO_CONNECTION_PROPERTY to = from, *in = &from, *out = &to;
      if (watched)
        watch.arm();
      rt->APOProcess(1, &in, 1, &out);
      watch.disarm();
    }
  }
  // As Windows does it after a change in the store.
  void hear(const PROPERTYKEY& key) {
    APO_NOTIFICATION told{};
    told.type = APO_NOTIFICATION_TYPE_SYSTEM_EFFECTS_PROPERTY_CHANGE;
    told.audioSystemEffectsPropertyChange.propertyStoreContext = id;
    told.audioSystemEffectsPropertyChange.propertyKey = key;
    notifications->HandleNotification(&told);
  }

  bool watched = true; // the audio call may not call Windows, unless other threads are at work
  reference<IAudioProcessingObject> apo;
  reference<IAudioProcessingObjectRT> rt;
  reference<IAudioProcessingObjectConfiguration> configuration;
  reference<IAudioProcessingObjectNotifications> notifications;

private:
  std::size_t at_ = 0;
};
// Tells these streams of each change for as long as it lives.
struct telling {
  computer& on;
  telling(computer& of, std::vector<stream*> whom) : on(of) {
    on.device.store.changed = [whom = std::move(whom)](const PROPERTYKEY& key) {
      for (stream* each : whom)
        each->hear(key);
    };
  }
  ~telling() { on.device.store.changed = nullptr; }
  telling(const telling&) = delete;
};
bool about(audio::decibels is, double wanted) { return std::fabs(is.value - wanted) < 0.1; }
bool kept_as(const PROPVARIANT& is, double wanted) {
  return is.vt == VT_R8 && std::fabs(is.dblVal - wanted) < 0.1;
}
} // namespace
VTR_AUDIO_EFFECT(roomy)

TEST_CASE("room: the effect that plays answers each question with its numbers of now") {
  computer on;
  on.settings.save({.room = audio::way::gives_way});
  stream one(on);
  const telling all(on, {&one});
  REQUIRE(one.begin() == S_OK);
  auto now = on.settings.ask_room();
  REQUIRE(now.size() == 1);
  CHECK(about(now[0].left, 6) && now[0].less.value == 0 && !now[0].needed);
  one.play(10, 8); // 2 dB more than there is: 1 from all of the sound and 1 from the bass
  now = on.settings.ask_room();
  REQUIRE(now.size() == 1);
  CHECK(about(now[0].left, 7) && about(now[0].less, 1) && !now[0].needed);
  one.play(60, 5);
  now = on.settings.ask_room();
  REQUIRE(now.size() == 1);
  REQUIRE(now[0].needed.has_value());
  CHECK(about(*now[0].needed, 8));
  // It is no setting: nothing of it is kept with them.
  CHECK(on.kept(fx::windows::question_key).vt == VT_EMPTY);
  CHECK(on.kept(fx::windows::first_answer_key).vt == VT_EMPTY);
  CHECK(on.settings.load().room == audio::way::gives_way);
  CHECK_EQ(on.device.store.open.load(), 0);
}

TEST_CASE("room: when nothing plays nobody answers, and an earlier answer is not taken for one") {
  computer on;
  stream one(on);
  const telling all(on, {&one});
  const auto took = [&] {
    const auto from = GetTickCount64();
    CHECK(on.settings.ask_room().empty());
    return GetTickCount64() - from;
  };
  CHECK(took() >= 300); // it waited for one
  REQUIRE(one.begin() == S_OK);
  CHECK_EQ(on.settings.ask_room().size(), 1u);
  REQUIRE(one.end() == S_OK);
  CHECK(took() < 5000);
  // Nor when the effect does not hear of the question, as one of an older version.
  REQUIRE(one.begin() == S_OK);
  on.device.store.changed = nullptr;
  CHECK(on.settings.ask_room().empty());
}

TEST_CASE("room: an answer counts for its own question, and each question is a new one") {
  computer on;
  auto& store = on.device.store;
  std::uint64_t first = 0, second = 0;
  std::vector<fx::room_now> found;
  CHECK_EQ(fx::windows::read_question(store, id), 0u);
  REQUIRE(fx::windows::write_question(store, id, first) == S_OK);
  REQUIRE(fx::windows::write_question(store, id, second) == S_OK); // in the same tick, too
  CHECK(first != second);
  CHECK_EQ(fx::windows::read_question(store, id), second);
  const fx::room_now is{.left = audio::decibels(4), .less = audio::decibels(1)};
  const unsigned last = fx::windows::most_answers - 1;
  REQUIRE(fx::windows::write_answer(store, id, 0, first, is) == S_OK);
  REQUIRE(fx::windows::write_answer(store, id, last, second, is) == S_OK);
  REQUIRE(fx::windows::read_answers(store, id, second, found) == S_OK);
  REQUIRE(found.size() == 1);
  CHECK(found[0].left.value == 4 && found[0].less.value == 1 && !found[0].needed);
  // No number that an effect could not have is told as one.
  for (const double wild : {no_number, -1.0, 1e300}) {
    REQUIRE(fx::windows::write_answer(store, id, last, second, {.left = audio::decibels(wild)}) ==
            S_OK);
    REQUIRE(fx::windows::read_answers(store, id, second, found) == S_OK);
    CHECK(found.empty());
  }
}

TEST_CASE("room: the numbers are there before the time that says so") {
  computer on;
  std::uint64_t question = 0;
  REQUIRE(fx::windows::write_question(on.device.store, id, question) == S_OK);
  std::vector<fx::room_now> found;
  unsigned looks = 0, whole = 0, torn = 0;
  on.device.store.changed = [&](const PROPERTYKEY&) { // at every step of the writing
    ++looks;
    if (fx::windows::read_answers(on.device.store, id, question, found) == S_OK && !found.empty())
      ++(found[0].left.value == 4 && found[0].needed ? whole : torn);
  };
  REQUIRE(fx::windows::write_answer(on.device.store, id, 0, question,
                                    {.left = audio::decibels(4), .needed = audio::decibels(3)}) ==
          S_OK);
  on.device.store.changed = nullptr;
  CHECK(looks > 1);
  CHECK_EQ(whole, 1u);
  CHECK_EQ(torn, 0u);
}

TEST_CASE("room: of several sounds on one output each answers, and one that ended does not") {
  computer on;
  on.settings.save({.room = audio::way::sinks});
  stream one(on), other(on);
  const telling all(on, {&one, &other});
  REQUIRE(one.begin() == S_OK);
  REQUIRE(other.begin() == S_OK);
  other.play(5, 8);
  auto now = on.settings.ask_room();
  REQUIRE(now.size() == 2);
  const bool turned = now[0].left.value > now[1].left.value;
  CHECK(about(now[turned ? 1 : 0].left, 6) && about(now[turned ? 0 : 1].left, 8));
  REQUIRE(one.end() == S_OK);
  now = on.settings.ask_room();
  REQUIRE(now.size() == 1);
  CHECK(about(now[0].left, 8));
}

TEST_CASE("room: an effect that finds no place does not answer, and a place is given back") {
  computer on;
  std::vector<std::unique_ptr<stream>> many;
  std::vector<stream*> whom;
  for (unsigned i = 0; i <= fx::windows::most_answers; ++i) {
    many.push_back(std::make_unique<stream>(on));
    REQUIRE(many.back()->begin() == S_OK);
    whom.push_back(many.back().get());
  }
  {
    const telling all(on, whom);
    CHECK_EQ(on.settings.ask_room().size(), std::size_t{fx::windows::most_answers});
  }
  many.erase(many.begin(), many.end() - 1); // the last one, which had found none, begins again
  REQUIRE(many[0]->end() == S_OK);
  REQUIRE(many[0]->begin() == S_OK);
  const telling all(on, {many[0].get()});
  CHECK_EQ(on.settings.ask_room().size(), 1u);
}

TEST_CASE("room: what a sound needed is kept when it ends, and holds for the next from the start") {
  computer on;
  on.settings.save({.room = audio::way::remembers});
  {
    stream one(on);
    const telling all(on, {&one});
    REQUIRE(one.begin() == S_OK);
    one.play(30, 5); // not a minute yet
    REQUIRE(one.end() == S_OK);
    CHECK(on.kept(fx::windows::needed_key).vt == VT_EMPTY);
    CHECK(!on.settings.needed());
    REQUIRE(one.begin() == S_OK);
    one.play(70, 5);
    CHECK(on.kept(fx::windows::needed_key).vt == VT_EMPTY); // while it plays nothing is written
    REQUIRE(one.end() == S_OK);
    CHECK(kept_as(on.kept(fx::windows::needed_key), 5));
    REQUIRE(on.settings.needed().has_value());
    CHECK(about(*on.settings.needed(), 5));
  }
  stream later(on); // as after a restart
  const telling all(on, {&later});
  REQUIRE(later.begin() == S_OK);
  const auto now = on.settings.ask_room();
  REQUIRE(now.size() == 1);
  CHECK(about(now[0].left, 6)); // and 1 dB to spare, where all of it would be 9
  REQUIRE(now[0].needed.has_value());
  CHECK(about(*now[0].needed, 5));
}

TEST_CASE("room: a sound that taught nothing new writes nothing when it ends") {
  computer on;
  on.keep(4);
  stream one(on);
  int written = 0;
  on.device.store.changed = [&](const PROPERTYKEY& key) {
    written += key.pid == fx::windows::needed_key;
  };
  REQUIRE(one.begin() == S_OK);
  one.play(1, 2);
  REQUIRE(one.end() == S_OK);
  CHECK_EQ(written, 0);
  REQUIRE(one.begin() == S_OK);
  one.play(1, 6);
  REQUIRE(one.end() == S_OK);
  CHECK_EQ(written, 1);
  CHECK(kept_as(on.kept(fx::windows::needed_key), 6));
  CHECK(one.end() != S_OK); // there is no sound to end
  CHECK_EQ(written, 1);
  on.device.store.changed = nullptr;
}

TEST_CASE("room: a stored need that no sound can have counts as none") {
  for (const double wild : {no_number, -3.0, 1e300, 100.5}) {
    computer on;
    on.keep(wild);
    on.settings.save({.room = audio::way::remembers});
    CHECK(!on.settings.needed());
    stream one(on);
    const telling all(on, {&one});
    REQUIRE(one.begin() == S_OK);
    const auto now = on.settings.ask_room();
    REQUIRE(now.size() == 1);
    CHECK(about(now[0].left, 9) && !now[0].needed);
  }
}

TEST_CASE("room: who may not write is told so, and an effect that may not plays on") {
  computer on;
  on.keep(2);
  stream one(on);
  const telling all(on, {&one});
  REQUIRE(one.begin() == S_OK);
  const auto no_right = [&] {
    try {
      (void)on.settings.ask_room();
    } catch (const vtr::state_conflict& e) {
      return e.is(fx::settings_error::no_right);
    }
    return false;
  };
  on.device.store.read_only = true;
  CHECK(no_right());
  CHECK(on.settings.needed().has_value()); // to read it needs none
  on.device.store.read_only = false;
  on.device.store.unwritable = fx::windows::question_key;
  CHECK(no_right());
  // The effect's own answer and what it keeps: a line in the log, and nothing else.
  on.device.store.unwritable = fx::windows::first_answer_key;
  CHECK(on.settings.ask_room().empty());
  CHECK(on.logged("it cannot answer how much room it leaves"));
  on.device.store.unwritable = fx::windows::needed_key;
  one.play(1, 7);
  CHECK(one.end() == S_OK);
  CHECK(on.logged("it cannot keep how much room was needed"));
  CHECK(kept_as(on.kept(fx::windows::needed_key), 2));
  CHECK(one.begin() == S_OK);
  CHECK_EQ(on.device.store.open.load(), 0);
}

namespace {
// Sets the hook of the fakes for as long as it lives.
struct at_each_call {
  explicit at_each_call(std::function<void(const char*)> what) {
    fake::when_called = std::move(what);
  }
  ~at_each_call() { fake::when_called = nullptr; }
  at_each_call(const at_each_call&) = delete;
};
} // namespace

TEST_CASE("room: while it answers or keeps a number, another call of the effect need not wait") {
  computer on;
  on.keep(2);
  stream one(on);
  const telling all(on, {&one});
  REQUIRE(one.begin() == S_OK);
  one.play(1, 7);
  std::vector<std::thread> others;
  unsigned calls = 0, waited = 0;
  {
    const at_each_call hook([&](const char*) {
      ++calls;
      std::promise<void> done;
      const auto through = done.get_future();
      others.emplace_back([apo = one.apo.get(), done = std::move(done)]() mutable {
        HNSTIME time = 0;
        (void)apo->GetLatency(&time);
        done.set_value();
      });
      if (waited == 0)
        waited += through.wait_for(std::chrono::seconds(5)) != std::future_status::ready;
    });
    CHECK_EQ(on.settings.ask_room().size(), 1u);
    CHECK(one.end() == S_OK);
  }
  for (auto& each : others)
    each.join();
  CHECK(calls > 10);
  CHECK_EQ(waited, 0u);
}

TEST_CASE("room: a question may come while a sound begins, plays, ends, or its effect goes") {
  computer on;
  on.keep(2);
  std::atomic<bool> done{false};
  std::unique_ptr<stream> plays;
  fx::windows::lock theirs; // the engine's: it tells no object that it has let go of
  reference<IAudioProcessingObjectNotifications> told;
  on.device.store.changed = [&](const PROPERTYKEY& key) {
    reference<IAudioProcessingObjectNotifications> whom;
    {
      const fx::windows::holding held(theirs);
      if (told.get() == nullptr ||
          told->QueryInterface(__uuidof(IAudioProcessingObjectNotifications), whom.any()) != S_OK)
        return;
    }
    APO_NOTIFICATION is{};
    is.type = APO_NOTIFICATION_TYPE_SYSTEM_EFFECTS_PROPERTY_CHANGE;
    is.audioSystemEffectsPropertyChange.propertyStoreContext = id;
    is.audioSystemEffectsPropertyChange.propertyKey = key;
    whom->HandleNotification(&is); // the last reference may be this one
  };
  unsigned wild = 0, asked = 0;
  std::thread asks([&] {
    std::uint64_t question = 0;
    std::vector<fx::room_now> found;
    for (; !done; ++asked) {
      (void)fx::windows::write_question(on.device.store, id, question);
      (void)fx::windows::read_answers(on.device.store, id, question, found);
      for (const auto& each : found)
        wild += each.left.value < 0 || each.left.value > 9.01;
    }
  });
  for (int i = 0; i < 300; ++i) {
    plays = std::make_unique<stream>(on);
    plays->watched = false;
    {
      const fx::windows::holding held(theirs);
      REQUIRE(plays->apo->QueryInterface(__uuidof(IAudioProcessingObjectNotifications),
                                         told.any()) == S_OK);
    }
    REQUIRE(plays->begin() == S_OK);
    plays->play(0.2, i % 9);
    if (i % 3 != 0)
      CHECK(plays->end() == S_OK);
    {
      const fx::windows::holding held(theirs);
      told = {};
    }
    plays.reset();
  }
  done = true;
  asks.join();
  on.device.store.changed = nullptr;
  CHECK(asked > 0);
  CHECK_EQ(wild, 0u);
  CHECK_EQ(on.device.store.open.load(), 0);
  CHECK(DllCanUnloadNow() == S_OK); // and nothing of them is left
}
