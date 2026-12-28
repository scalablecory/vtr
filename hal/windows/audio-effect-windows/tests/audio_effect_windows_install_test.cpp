// What installs an effect, without a computer to install it on: what is changed in a sound card's
// keys, the texts of the packages, and the steps, failed and cut off at every place. Nothing
// here touches the registry; that Windows takes all of it, tools/winvm tries in a machine.
#include "../src/driver_package.hpp"
#include "../src/install_steps.hpp"
#include <algorithm>
#include <functional>
#include <span>
#include <string>
#include <vector>
#include <vtr/audio_effect/installation.hpp>
#include <vtr/testing/testing.hpp>

namespace {
namespace fx = vtr::audio_effect;
namespace win = vtr::audio_effect::windows;
using fx::install_error;
using fx::install_step;
using texts = std::vector<std::string>;
constexpr const char* ours = "{3F1C7A52-9F0E-4B63-8A51-6D0C217E94B8}";
constexpr const char* theirs = "{5B0E6C0A-6D3F-4B0C-8E0D-3C1D7A7E5A02}";
constexpr std::array<std::uint8_t, 16> id_bytes{0x3f, 0x1c, 0x7a, 0x52, 0x9f, 0x0e, 0x4b, 0x63,
                                                0x8a, 0x51, 0x6d, 0x0c, 0x21, 0x7e, 0x94, 0xb8};
std::string place(int number) {
  return "{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D}," + std::to_string(number);
}
std::string modes(int number) {
  return "{D3993A3F-99C2-4402-B5EC-A92A0367664B}," + std::to_string(number);
}
const texts usual{"{C18E2F7E-933D-4965-B7D1-1EEF228D2AF3}",
                  "{98951333-B9CD-48B1-A0A3-FF40682D73F7}",
                  "{FC1CFC9B-B9D6-4CFA-B5E0-4BB2166878B2}"};

template <class Kind, class Call>
bool throws(install_error why, const Call& call) {
  try {
    call();
  } catch (const Kind& e) {
    return e.is(why);
  } catch (...) {
    return false;
  }
  return false;
}
bool refused(const win::effect_key& key) {
  return throws<vtr::state_conflict>(install_error::makers_effects,
                                     [&] { (void)win::to_bring(key, ours); });
}

// As Windows' driver installation carries the lines out.
void bring(win::effect_key& to) {
  for (const auto& each : win::to_bring(to, ours)) {
    if (!each.list) {
      to.values[each.name] = win::text_value(each.texts.front());
      continue;
    }
    const auto at = to.values.find(each.name);
    texts all = at == to.values.end() ? texts{} : *win::texts_of(at->second);
    for (const auto& one : each.texts)
      if (std::ranges::none_of(all, [&](const auto& has) { return win::same_name(has, one); }))
        all.push_back(one);
    to.values[each.name] = win::list_value(all);
  }
  to.keys.emplace_back(ours);
}
void take_out(win::effect_key& of) {
  const auto what = win::to_take_out(of, ours);
  for (const auto& [name, value] : what.values)
    if (value)
      of.values[name] = *value;
    else
      of.values.erase(name);
  std::erase_if(of.keys, [](const auto& key) { return win::same_name(key, ours); });
  if (what.whole_key)
    of = {.number = of.number, .values = {}, .keys = {}};
}
texts list_of(const win::effect_key& key, const std::string& name) {
  const auto at = key.values.find(name);
  return at == key.values.end() ? texts{} : win::texts_of(at->second).value_or(texts{"?"});
}
} // namespace

TEST_CASE("install: a card without effects gets one in a list, and is as before without it") {
  win::effect_key key{.number = "0", .values = {}, .keys = {}};
  CHECK(!win::has_makers_effects(key, ours));
  bring(key);
  CHECK(list_of(key, place(15)) == texts{ours});
  CHECK(list_of(key, modes(7)) == usual);
  CHECK(list_of(key, place(0)) == texts{"{00000000-0000-0000-0000-000000000000}"});
  CHECK_EQ(key.values.size(), 3u);
  CHECK(!win::has_makers_effects(key, ours));
  CHECK(win::to_bring(key, ours).empty()); // it is in
  CHECK(win::to_take_out(key, ours).whole_key);
  take_out(key);
  CHECK(key.values.empty());
  CHECK(key.keys.empty());
}

TEST_CASE("install: a maker's effects stay byte for byte, whatever is done beside them") {
  std::vector<win::effect_key> cards(3, {.number = "0", .values = {}, .keys = {theirs}});
  cards[0].values = {{place(5), win::text_value(theirs)}, {place(6), win::text_value(theirs)}};
  cards[1].values = {
      {place(13), win::list_value({theirs})}, {place(14), win::list_value({theirs})},
      {place(15), win::list_value({theirs})}, {place(19), win::list_value({theirs})},
      {place(20), win::list_value({theirs})}, {modes(7), win::list_value({usual[0]})}};
  // Vista's way beside a list, which is silent already.
  cards[2].values = {{place(2), win::text_value(theirs)}, {place(15), win::list_value({theirs})}};
  for (const auto& before : cards) {
    CHECK(win::has_makers_effects(before, ours));
    auto key = before;
    bring(key);
    for (const auto& [name, value] : before.values)
      if (name != place(15))
        CHECK(key.values.at(name) == value);
    const texts list = list_of(key, place(15));
    CHECK(list.back() == ours);
    CHECK_EQ(list.size(), list_of(before, place(15)).size() + 1);
    CHECK(!win::to_take_out(key, ours).whole_key);
    take_out(key);
    // The kinds and the modes that an endpoint effect needs stay only where one is.
    if (before.values.contains(place(15)) && !before.values.contains(modes(7)))
      key.values.erase(modes(7));
    CHECK(key.values == before.values);
    CHECK(key.keys == before.keys);
  }
}

TEST_CASE("install: effects that cannot be heard beside ours are refused, and odd values") {
  for (const int alone : {1, 2, 7})
    CHECK(
        refused({.number = "0", .values = {{place(alone), win::text_value(theirs)}}, .keys = {}}));
  CHECK(refused(
      {.number = "0",
       .values = {{place(7), win::text_value(theirs)}, {place(15), win::list_value({theirs})}},
       .keys = {}}));
  // One that was silent already, as a driver for old and new Windows has it.
  for (const int plays : {5, 6, 13, 14})
    CHECK(!refused(
        {.number = "0",
         .values = {{place(2), win::text_value(theirs)}, {place(plays), win::text_value(theirs)}},
         .keys = {}}));
  const win::reg_value number{.type = 4, .bytes = std::vector<std::byte>(4)};
  const win::reg_value half{.type = 1, .bytes = std::vector<std::byte>(3)};
  const win::reg_value foreign{.type = 1, .bytes = {std::byte{1}, std::byte{4}}};
  for (const auto& odd : {number, half, foreign})
    for (const int at : {7, 15})
      CHECK(refused({.number = "0", .values = {{place(at), odd}}, .keys = {}}));
  // An empty one names nothing.
  CHECK(!refused({.number = "0", .values = {{place(7), win::text_value("")}}, .keys = {}}));
}

TEST_CASE("install: what comes to the keys afterwards stays when ours goes") {
  win::effect_key key{.number = "0", .values = {}, .keys = {}};
  bring(key);
  // Names and ids come back in small letters, and a driver's update adds its own.
  std::string small = ours;
  std::ranges::transform(small, small.begin(), [](char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
  });
  key.values[place(15)] = win::list_value({small, theirs});
  key.keys = {small, theirs};
  CHECK(win::to_bring(key, ours).empty());
  take_out(key);
  CHECK(list_of(key, place(15)) == texts{theirs});
  CHECK(list_of(key, modes(7)) == usual); // which theirs needs now
  CHECK(key.keys == texts{theirs});
  const auto after = key.values;
  take_out(key); // twice is once
  CHECK(key.values == after);
  // Nothing of ours was in these: they are not touched, though they look like ours.
  const win::effect_key like{.number = "0",
                             .values = {{modes(7), win::list_value(usual)},
                                        {place(0), win::text_value("{00000000-0000-0000-0000-"
                                                                   "000000000000}")}},
                             .keys = {}};
  CHECK(win::to_take_out(like, ours).values.empty());
  CHECK(!win::to_take_out(like, ours).whole_key);
  win::effect_key kind_alone = like;
  kind_alone.values.erase(modes(7));
  CHECK(!win::to_take_out(kind_alone, ours).whole_key);
}

namespace {
win::package_names called(const char* name) {
  return {{.id = "", .name = name, .maker = "vtr"}, id_bytes};
}
} // namespace

TEST_CASE("install: the names follow from the effect's id and title") {
  const win::package_names of = called("Night 50% \"loud\"");
  CHECK_EQ(of.id, std::string(ours));
  CHECK_EQ(of.extension, std::string("{3F1C7A52-9F0E-4B63-8A51-6D0C217E94B9}"));
  CHECK_EQ(of.component, std::string("SWC\\VEN_VTR&AID_3F1C7A52"));
  CHECK_EQ(of.folder, std::string("Night 50 loud"));
  CHECK_EQ(of.dll, std::string("vtr_night50loud_3F1C7A52.dll"));
  CHECK_EQ(of.card_inf, std::string("vtr_night50loud_3F1C7A52_card.inf"));
  CHECK_EQ(of.subject, std::string("CN=vtr Night 50 loud on this computer"));
  // One command of the script in one line: a formatter once broke it, and the key stayed.
  CHECK(win::signing_script.contains(".Thumbprint)\" -DeleteKey\n"));
  for (const char* bad : {"", "...", "a\nb", "a\x7f"}) {
    bool threw = false;
    try {
      (void)called(bad);
    } catch (const vtr::invalid_argument&) {
      threw = true;
    }
    CHECK(threw);
  }
}

TEST_CASE("install: the packages' texts name the effect, the card and only what is brought") {
  const win::package_names of = called("Night 50% \"loud\"");
  const std::string own = win::component_text(of, "0.1.0.0", "12/25/2026");
  const auto has = [](const std::string& in, const std::string& line) {
    return in.contains("\r\n" + line + "\r\n");
  };
  CHECK(own.starts_with("[Version]\r\n"));
  CHECK(has(own, "DriverVer = 12/25/2026,0.1.0.0"));
  CHECK(has(own, "%Title% = Effect,SWC\\VEN_VTR&AID_3F1C7A52"));
  CHECK(has(own, "Title = \"Night 50%% \"\"loud\"\"\""));
  CHECK(has(own, "HKR,\"Classes\\CLSID\\" + of.id + "\\InProcServer32\",,0x00020000,\"%13%\\" +
                     of.dll + "\""));
  CHECK(has(own,
            "HKR,\"AudioEngine\\AudioProcessingObjects\\" + of.id + "\",\"Flags\",0x00010001,0xF"));
  win::card_place card{.hardware = "HDAUDIO\\FUNC_01&VEN_1AF4&DEV_0012",
                       .reference = "eLineOutTopo",
                       .keys = {{.number = "0", .values = {}, .keys = {}}}};
  std::string its = win::card_text(of, "0.1.0.0", "12/25/2026", card);
  CHECK(has(its, "ExtensionId = " + of.extension));
  CHECK(has(its, "%Title% = Card,HDAUDIO\\FUNC_01&VEN_1AF4&DEV_0012"));
  CHECK(has(its, "AddComponent = vtr_night50loud_3F1C7A52,,Component"));
  CHECK(has(its, "ComponentIDs = VEN_VTR&AID_3F1C7A52"));
  CHECK(has(its, "AddInterface = {6994AD04-93EF-11D0-A3CC-00A0C9223196},\"eLineOutTopo\",Output"));
  CHECK(has(its, "HKR,\"FX\\0\",\"" + place(15) + "\",0x00010008,\"" + ours + "\""));
  CHECK(has(its, "HKR,\"FX\\0\\" + of.id + "\\User\",,0x00000010"));
  // One that has it already gets no line but those of its settings.
  bring(card.keys[0]);
  its = win::card_text(of, "0.1.0.0", "12/25/2026", card);
  CHECK(!its.contains(place(15)));
  CHECK(its.contains("\\User\""));
  for (const char* bad : {"", "a,b", "a\"b", "a\r\nb", "a%b", "a;b"}) {
    bool threw = false;
    try {
      (void)win::card_text(of, "0.1.0.0", "12/25/2026",
                           {.hardware = card.hardware, .reference = bad, .keys = {}});
    } catch (const vtr::invalid_argument&) {
      threw = true;
    }
    CHECK(threw);
  }
}

TEST_CASE("install: a card's model is its shortest identifier, of the kinds that were tried") {
  CHECK_EQ(win::model_of({"HDAUDIO\\FUNC_01&VEN_1AF4&DEV_0012&SUBSYS_1AF40012&REV_1001",
                          "HDAUDIO\\FUNC_01&VEN_1AF4&DEV_0012&SUBSYS_1AF40012",
                          "HDAUDIO\\FUNC_01&VEN_1AF4&DEV_0012&REV_1001",
                          "HDAUDIO\\FUNC_01&VEN_1AF4&DEV_0012", "HDAUDIO\\FUNC_01"}),
           std::string("HDAUDIO\\FUNC_01&VEN_1AF4&DEV_0012"));
  CHECK_EQ(win::model_of({"USB\\VID_1234&PID_5678&REV_0100&MI_00", "USB\\VID_1234&PID_5678&MI_00"}),
           std::string("USB\\VID_1234&PID_5678&MI_00"));
  CHECK(win::model_of({"BTHENUM\\{0000110b-0000-1000-8000-00805f9b34fb}", "ROOT\\MEDIA"}).empty());
}

namespace {
// A computer whose steps can fail, or end the program, at every call.
struct fake_computer final : win::computer {
  std::optional<win::journal> written;
  bool program = false, files = false, listed = false, key = false, made = false, trusted = false;
  bool effect = false, card = false, in_keys = false, there = true;
  bool settings = false; // a listener's
  win::volume loud{.level = 0.3F, .muted = true};
  win::trial tried = win::trial::heard;

  int calls = 0;
  int fails_at = -1;      // this call throws, before or after it did its work
  int also_fails_at = -1; // and this one
  bool after = false;
  bool ends = false; // and all calls after it do nothing: the program is gone
  bool gone = false;

  void at(const std::function<void()>& work) {
    const int now = calls++;
    const bool fails = now == fails_at || now == also_fails_at;
    if (!gone && (!fails || after))
      work();
    gone = gone || (fails && ends);
    if (fails || gone)
      vtr::raise<vtr::io_failure>(install_error::windows);
  }
  void again() { // the program is started once more
    gone = false;
    fails_at = also_fails_at = -1;
  }
  bool operator==(const fake_computer& other) const {
    return written.has_value() == other.written.has_value() && program == other.program &&
           files == other.files && listed == other.listed && key == other.key &&
           made == other.made && trusted == other.trusted && effect == other.effect &&
           card == other.card && in_keys == other.in_keys && loud == other.loud;
  }

  std::optional<win::journal> read_journal() override {
    std::optional<win::journal> got;
    at([&] { got = written; });
    return got;
  }
  void write_journal(const win::journal& what) override {
    at([&] { written = what; });
  }
  void erase_journal() override {
    at([&] { written.reset(); });
  }
  void copy_program() override {
    at([&] { program = files = true; });
  }
  void erase_program() override {
    at([&] { program = files = false; });
  }
  void erase_package_files() override {
    at([&] { files = made = false; });
  }
  void list_program() override {
    at([&] { listed = true; });
  }
  void unlist_program() override {
    at([&] { listed = false; });
  }
  void sign() override {
    CHECK(files);
    key = !gone;
    at([&] { made = true; });
    key = false; // which a script that is cut off leaves
  }
  void forget_key() override {
    at([&] { key = false; });
  }
  void trust() override {
    CHECK(made);
    at([&] { trusted = true; });
  }
  void distrust() override {
    at([&] { trusted = false; });
  }
  void add_effect() override {
    CHECK(trusted);
    at([&] { effect = true; });
  }
  void add_card() override {
    CHECK(trusted);
    CHECK(effect);
    at([&] {
      card = in_keys = true;
      loud = {}; // a new output, as Windows sees it
    });
  }
  void remove_card() override {
    CHECK((!in_keys || fails_at >= 0)); // or the output that Windows makes now still has it
    at([&] {
      if (card)
        loud = {};
      card = false;
    });
  }
  void remove_effect() override {
    at([&] { effect = false; });
  }
  void clean_cards() override {
    at([&] {
      if (in_keys)
        loud = {};
      in_keys = false;
    });
  }
  std::optional<win::volume> read_volume(const std::string& of) override {
    CHECK_EQ(of, std::string("card"));
    std::optional<win::volume> got;
    at([&] {
      if (there)
        got = loud;
    });
    return got;
  }
  void set_volume(const std::string& of, const win::volume& to) override {
    CHECK_EQ(of, std::string("card"));
    at([&] {
      if (there)
        loud = to;
    });
  }
  win::trial try_it(const std::string&) override {
    CHECK(in_keys);
    CHECK(!trusted); // it ended before
    at([] {});
    return tried;
  }
  void forget_settings() override {
    at([&] { settings = settings && !in_keys; }); // without the keys Windows opens no store
  }
};
// How many calls a whole installation makes, and a whole removal.
int calls_of(fake_computer& on, bool remove) {
  on.calls = 0;
  install_step at{};
  if (remove)
    win::remove_from(on, {}, at);
  else
    CHECK(win::install_on(on, "card", {}, at) == fx::install_end::heard);
  return on.calls;
}
} // namespace

TEST_CASE("install: whole, it leaves the effect, its program and its entry, and no trust") {
  const fake_computer before;
  fake_computer on;
  std::vector<install_step> steps;
  install_step at{};
  CHECK(win::install_on(
            on, "card", [&](install_step step) { steps.push_back(step); }, at) ==
        fx::install_end::heard);
  CHECK_EQ(steps.size(), 10u);
  CHECK(std::ranges::is_sorted(steps));
  CHECK((on.effect && on.card && on.in_keys && on.program && on.listed));
  CHECK((!on.trusted && !on.key && !on.files && !on.made));
  CHECK(on.written->whole);
  CHECK(on.loud == before.loud);
  // A second one changes nothing.
  const int calls = on.calls;
  CHECK(throws<vtr::state_conflict>(install_error::installed,
                                    [&] { (void)win::install_on(on, "card", {}, at); }));
  CHECK_EQ(on.calls, calls + 1);
  // The volume that was set since is kept.
  on.loud = {.level = 0.8F};
  on.settings = true;
  win::remove_from(on, {}, at);
  CHECK(!on.settings);
  CHECK(on.loud == win::volume{.level = 0.8F});
  on.loud = before.loud;
  CHECK(on == before);
}

TEST_CASE("install: a step that fails, wherever, is taken back at once") {
  const fake_computer before;
  fake_computer whole;
  const int all = calls_of(whole, false);
  for (int call = 0; call < all; ++call)
    for (const bool after : {false, true}) {
      fake_computer on;
      on.fails_at = call;
      on.after = after;
      install_step at{};
      CHECK(throws<vtr::io_failure>(install_error::windows,
                                    [&] { (void)win::install_on(on, "card", {}, at); }));
      CHECK(on == before);
    }
}

TEST_CASE("install: cut off at any call, it is removed, or installed, by the next one") {
  const fake_computer before;
  fake_computer whole;
  const int all = calls_of(whole, false);
  for (int call = 0; call < all; ++call)
    for (const bool after : {false, true})
      for (const bool installs : {false, true}) {
        fake_computer on;
        on.fails_at = call;
        on.after = after;
        on.ends = true;
        install_step at{};
        try {
          (void)win::install_on(on, "card", {}, at);
        } catch (const vtr::io_failure&) { // NOLINT(bugprone-empty-catch): it cannot say more
        }
        on.again();
        if (on.written && on.written->whole)
          continue; // the last call had done its work
        if (installs) {
          CHECK(win::install_on(on, "card", {}, at) == fx::install_end::heard);
          CHECK(on == whole);
        }
        win::remove_from(on, {}, at);
        CHECK(on == before);
      }
}

TEST_CASE("install: a removal that fails or is cut off anywhere is ended by the next one") {
  const fake_computer before;
  fake_computer whole;
  (void)calls_of(whole, false);
  fake_computer gone = whole;
  const int all = calls_of(gone, true);
  for (int call = 0; call < all; ++call)
    for (const bool after : {false, true})
      for (const bool ends : {false, true}) {
        fake_computer on = whole;
        on.calls = 0;
        on.fails_at = call;
        on.after = after;
        on.ends = ends;
        install_step at{};
        CHECK(throws<vtr::io_failure>(install_error::left_over,
                                      [&] { win::remove_from(on, {}, at); }));
        CHECK(!on.trusted);
        on.again();
        win::remove_from(on, {}, at);
        CHECK(on == before);
      }
}

TEST_CASE("install: a removal tells each step once and does it, whoever fails, does or is told") {
  using enum install_step;
  const std::vector<install_step> all{trust,  signing, volume, card,   effect,
                                      volume, program, listed, journal};
  constexpr std::size_t needed_again = 7; // what is behind these goes when nothing failed
  const fake_computer before;
  fake_computer whole;
  (void)calls_of(whole, false);
  fake_computer gone = whole;
  const int calls = calls_of(gone, true);
  constexpr int the_journal = 2; // the call that reads it
  for (int call = -1; call < calls; ++call)
    for (int throws_at = -1; throws_at <= int(all.size()); ++throws_at) {
      fake_computer on = whole;
      on.calls = 0;
      on.fails_at = call;
      std::vector<install_step> told;
      // Once at one of them, and in the last round at each.
      const auto progress = [&](install_step step) {
        told.push_back(step);
        if (int(told.size()) - 1 == throws_at || throws_at == int(all.size()))
          throw 1;
      };
      install_step at{};
      bool failed = false;
      try {
        win::remove_from(on, progress, at);
      } catch (const vtr::io_failure& e) {
        failed = e.is(install_error::left_over);
      }
      CHECK_EQ(failed, call >= 0 || throws_at >= 0);
      CHECK(told.size() <= all.size());
      CHECK(std::ranges::equal(told, std::span(all).first(std::min(told.size(), all.size()))));
      CHECK(told.size() >= (call == the_journal ? 2 : needed_again));
      if (call < 0) {
        CHECK((!on.trusted && !on.effect && !on.card && !on.in_keys && !on.files));
        CHECK(on.loud == before.loud);
        CHECK((on.written.has_value() == failed || throws_at == int(all.size()) - 1));
      }
      on.again();
      if (on.written)
        win::remove_from(on, {}, at);
      CHECK(on == before);
    }
}

TEST_CASE("install: a failure whose taking back fails too says so, and keeps the journal") {
  fake_computer on;
  on.fails_at = 9;
  on.also_fails_at = 14;
  install_step at{};
  CHECK(throws<vtr::io_failure>(install_error::left_over,
                                [&] { (void)win::install_on(on, "card", {}, at); }));
  CHECK(on.written.has_value());
  on.again();
  win::remove_from(on, {}, at);
  CHECK(on == fake_computer());
}

TEST_CASE("install: an effect that the engine plays without is taken back out") {
  fake_computer on;
  on.tried = win::trial::not_heard;
  install_step at{};
  CHECK(throws<vtr::io_failure>(install_error::not_heard,
                                [&] { (void)win::install_on(on, "card", {}, at); }));
  CHECK(at == install_step::heard);
  CHECK(on == fake_computer());
  on.tried = win::trial::not_opened;
  CHECK(win::install_on(on, "card", {}, at) == fx::install_end::not_tried);
  CHECK(on.written->whole);
}

TEST_CASE("install: a card that is gone is no hindrance to a removal, but to an installation") {
  fake_computer on;
  install_step at{};
  (void)win::install_on(on, "card", {}, at);
  on.there = false;
  win::remove_from(on, {}, at);
  CHECK(!on.written);
  const int calls = on.calls;
  CHECK(throws<vtr::io_failure>(install_error::windows,
                                [&] { (void)win::install_on(on, "card", {}, at); }));
  CHECK_EQ(on.calls, calls + 2); // nothing was begun
}
