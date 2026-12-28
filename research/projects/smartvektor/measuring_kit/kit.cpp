// The measuring kit over files, for its tests and for recordings that are there already:
//
//   kit signal TEST.wav [SONG.wav]              the test signal, with 40 s of the song at its end
//   kit signal TEST.wav SECONDS                 the same, with so much of a made-up song
//   kit read TEST.wav CABLE.wav                 the sound card alone
//   kit read TEST.wav CABLE.wav DEVICE.wav OUT [DEVICE.wav OUT]... [PAGE.html]
//                                               devices: OUT.csv of each, and a page of all
//
// It plays and records nothing; measure.cpp does.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <vtr/wav/file.hpp>

#include "excerpt.hpp"
#include "page.hpp"

namespace {
int fail(const std::string& what) {
  std::printf("%s\n", what.c_str());
  return 2;
}
std::optional<vtr::wav::sound> load(const char* name) {
  auto file = vtr::wav::load(name);
  if (file)
    return std::move(*file);
  std::printf("%s: %s\n", name, describe(file.error()));
  return std::nullopt;
}
int make(const char* name, const char* song) {
  const int seconds = song ? std::atoi(song) : 40;
  const bool made_up = !song || std::to_string(seconds) == song;
  if (made_up && (seconds < 1 || seconds > 40))
    return fail("a made-up song has 1 to 40 seconds");
  kit::stereo music = kit::stand_in(made_up ? seconds : 1);
  if (!made_up) {
    const auto file = vtr::wav::load(song, {.rate = kit::rate});
    if (!file)
      return fail(std::string(song) + ": " + describe(file.error()));
    for (std::size_t c = 0; c < 2; ++c) {
      music[c].clear();
      for (std::size_t i = 0; i < std::min(file->frames(), std::size_t(40 * kit::rate)); ++i)
        music[c].push_back(file->samples[i * file->channels + (file->channels > 1 ? c : 0)]);
    }
  }
  const kit::score what(static_cast<double>(music[0].size()) / kit::rate, 0,
                        kit::treble_beside(music, 0));
  const auto played = kit::perform(what, music);
  vtr::wav::sound out;
  out.rate = kit::rate;
  out.channels = 2;
  for (std::size_t i = 0; i < played[0].size(); ++i)
    for (const auto& side : played)
      out.samples.push_back(static_cast<float>(side[i]));
  const auto saved = vtr::wav::save(name, out, {.format = vtr::wav::pcm24});
  if (!saved)
    return fail(std::string(name) + ": " + describe(saved.error()));
  std::printf("%s: %.1f s, of which the first %.1f are a short take\n", name, what.seconds,
              what.enough);
  return 0;
}
int print(const kit::take& run) {
  std::printf("  %.0f Hz, %.1f s, loudest %.1f dB, clocks %.2f ppm apart%s\n", run.file_rate,
              run.seconds, run.peak_db, run.clock.drift_ppm, run.wanders ? " and uneven" : "");
  for (const auto& each : run.stop)
    std::printf("  AGAIN: %s\n", each.words.c_str());
  for (const auto& each : run.note)
    std::printf("  Note: %s\n", each.c_str());
  return run.usable() ? 0 : 1;
}
void numbers(const kit::take& run, const kit::take& card) {
  const auto f = kit::judge(run, card);
  std::printf("  FOUND: %s\n", f.names().c_str());
  std::printf("  steady %.2f dB at %.0f from %.0f; explained %.1f; bent %.2f dB %.2f %% at %.0f Hz "
              "%.0f dB%s; overtones %.3f %% of %.0f Hz at %.0f\n",
              f.steady, f.steady_hz, f.begins, f.explained, f.bent, f.bent_percent, f.bent_hz,
              f.bent_level, f.soft_end ? " soft" : "", f.most_overtones, f.overtones_hz,
              f.overtones_level);
  std::printf("  noise %.0f %.0f more %.0f; leak %.0f at %.0f (card %.0f); drift %.2f; left %.0f "
              "expected %.0f\n",
              f.noise_loud, f.noise_soft, f.noise_more, f.leak, f.leak_hz, f.card_leak, f.drift,
              f.left_over, f.expected);
  std::printf("  apart %.2f dB at %.0f Hz, beyond %.2f, %.0f against %.0f%s; quiet %.2f; right: "
              "%s\n",
              f.apart, f.apart_hz, f.apart_beyond, f.apart_loud, f.apart_soft,
              f.apart_unclear ? " unclear" : "", f.quiet, kit::judge(run, card, 1).names().c_str());
  const auto& ear = run.ears[0];
  if (!ear.song)
    return;
  std::printf("  song %.1f %.1f %.1f; ", ear.song->left_over, ear.song->left_after_gain,
              ear.song->left_after_moving);
  for (const auto& b : ear.song->bands)
    std::printf("%s %.2f..%.2f ", b.name, b.low, b.high);
  std::printf("\n  marks");
  for (std::size_t i = 0; i < ear.marks.size(); ++i)
    std::printf(" %.3f", ear.marks[i] - card.ears[0].marks[i]);
  std::printf("\n");
  for (const auto& tone : ear.stairs) {
    std::printf("  stairs");
    for (const auto& s : tone)
      std::printf("  %.2f/%.3f%%", s.gain, s.distortion);
    std::printf("\n");
  }
  for (const auto& j : ear.jumps)
    std::printf("  jump %.0f: %.2f in %.0f, back %.2f in %.0f waits %.0f passing %.2f\n", j.hz,
                j.moved, j.down_ms, j.returned, j.back_ms, j.waits_ms, j.passing);
  for (const auto* m : {&ear.many->loud, &ear.many->soft})
    std::printf("  many %.0f made %.0f %.0f %.0f noise %.0f %.0f %.0f\n", m->tones_db, m->made[0],
                m->made[1], m->made[2], m->noise[0], m->noise[1], m->noise[2]);
}
bool table(const std::string& name, const kit::result& of) {
  std::ofstream out(name);
  out << kit::table_of(of);
  return bool(out.flush());
}
} // namespace

int main(int count, char** words) {
  if (count >= 3 && std::strcmp(words[1], "signal") == 0)
    return make(words[2], count > 3 ? words[3] : nullptr);
  if (count < 4 || std::strcmp(words[1], "read") != 0)
    return fail("kit signal TEST.wav [SONG.wav | SECONDS] | "
                "kit read TEST.wav CABLE.wav [DEVICE.wav OUT]... [PAGE.html]");
  // After the pairs of names, one more is the page's.
  const bool paged = count > 6 && count % 2 != 0;
  const auto test = load(words[2]);
  if (!test || test->channels != 2)
    return 2;
  kit::stereo sent;
  for (std::size_t c = 0; c < 2; ++c)
    for (std::size_t i = 0; i < test->frames(); ++i)
      sent[c].push_back(test->samples[2 * i + c]);
  if (static_cast<double>(sent[0].size()) < kit::score().seconds * kit::rate)
    return fail(std::string(words[2]) + " is not the test signal");
  auto what = kit::score::of(sent, test->frames());
  for (auto& side : sent)
    side.resize(what.frames());
  if (const auto* song = what.first(kit::part::song)) {
    kit::stereo part;
    for (std::size_t c = 0; c < 2; ++c) {
      const auto its = kit::detail::cut(sent[c], song->start, song->seconds);
      part[c].assign(its.begin(), its.end());
    }
    what.over_song = kit::test_over_song(part, what);
  }
  const auto cable_file = load(words[3]);
  if (!cable_file)
    return 2;
  std::printf("The cable\n");
  const auto its = std::make_shared<const kit::take>(kit::receive(what, sent, *cable_file));
  const kit::take& cable = *its;
  if (print(cable) != 0)
    return 1;
  const auto wrong = kit::about_card(cable);
  for (const auto& each : wrong)
    std::printf("  AGAIN: %s\n", each.words.c_str());
  if (!wrong.empty())
    return 1;
  if (count < 6)
    return 0;
  int status = 0;
  std::vector<kit::unit> units;
  for (int i = 4; i + 1 < count; i += 2) {
    const auto device_file = load(words[i]);
    if (!device_file)
      return 2;
    std::printf("== %s\n", words[i + 1]);
    auto run = kit::receive(what, sent, *device_file);
    if (print(run) != 0) {
      status = 1;
      continue;
    }
    const auto all = kit::result_of(std::move(run), cable);
    numbers(all.run, cable);
    const auto said = kit::about_device(all, cable);
    for (const auto* some : {&said.answers, &said.details})
      for (const auto& each : *some)
        std::printf("  %s%s\n", some == &said.answers ? "* " : "- ", each.c_str());
    if (!table(std::string(words[i + 1]) + ".csv", all))
      return fail(std::string(words[i + 1]) + ".csv cannot be written");
    std::fflush(stdout);
    if (paged || count == 8)
      units.push_back({std::filesystem::path(words[i + 1]).filename().string(), "", all, its});
  }
  if (units.size() == 2)
    for (const auto& each :
         kit::between_two(units[0].of, units[0].name, units[1].of, units[1].name))
      std::printf("BETWEEN: %s\n", each.c_str());
  if (!paged || units.empty())
    return status;
  const auto page = kit::page_of(units, kit::versions_of(units, what, sent));
  std::ofstream out(words[count - 1], std::ios::binary);
  out << page;
  return out.flush() ? status : fail(std::string(words[count - 1]) + " cannot be written");
}
