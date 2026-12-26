// WAV files by name: what is there after a call that worked, and after one that did not.
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>
#include <vtr/testing/testing.hpp>
#include <vtr/wav/file.hpp>
namespace wav = vtr::wav;
namespace audio_sample = vtr::audio_sample;
namespace fs = std::filesystem;
using wav::problem, wav::file_error;

namespace {
// A folder of its own for each case, which goes with it.
class folder {
public:
  folder()
      : path_(fs::temp_directory_path() / ("vtr_wav_" + std::to_string(std::random_device{}()))) {
    fs::create_directory(path_);
  }
  folder(const folder&) = delete;
  folder& operator=(const folder&) = delete;
  ~folder() {
    std::error_code ignored;
    fs::remove_all(path_, ignored);
  }
  fs::path operator/(const char* name) const { return path_ / name; }
  // How many files are in it.
  [[nodiscard]] auto count() const {
    return std::distance(fs::directory_iterator(path_), fs::directory_iterator());
  }

private:
  fs::path path_;
};
std::string content(const fs::path& path) {
  std::ifstream file(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(file), {}};
}
void put(const fs::path& path, const std::string& bytes) {
  std::ofstream(path, std::ios::binary) << bytes;
}
wav::sound ramp(std::size_t frames, unsigned channels = 1) {
  wav::sound made;
  made.rate = 8000;
  made.channels = channels;
  for (std::size_t i = 0; i < frames * channels; ++i)
    made.samples.push_back(static_cast<float>(i % 100) / 128);
  return made;
}
constexpr auto unchanged = [](std::span<float>) {};
// What a call that was refused for `why` returns; no result with a value is equal to it.
std::unexpected<problem> refused(problem why) { return std::unexpected(why); }
} // namespace

TEST_CASE("wav file: a sound that is saved is loaded again") {
  const folder here;
  const auto what = ramp(20001, 2);
  const auto saved = wav::save(here / "a.wav", what);
  REQUIRE(saved);
  CHECK(saved->frames == 20001 && saved->clipped == 0 && !saved->cut_off);
  CHECK(here.count() == 1); // no ".part" beside it
  const auto back = wav::load(here / "a.wav");
  REQUIRE(back);
  CHECK(back->samples == what.samples && back->form() == what.form());
  const auto bytes = wav::to_bytes(what);
  REQUIRE(bytes);
  CHECK(content(here / "a.wav").size() == bytes->size());

  auto song = wav::open(here / "a.wav");
  REQUIRE(song);
  CHECK(song->path() == here / "a.wav" && song->frames_promised() == 20001);
  std::vector<float> heard;
  REQUIRE(song->each_block(
      [&](std::span<float> block) { heard.insert(heard.end(), block.begin(), block.end()); }));
  CHECK(heard == what.samples);
}
TEST_CASE("wav file: a sound is loaded at the rate that the program has, with every channel") {
  const folder here;
  for (const unsigned channels : {1u, 2u, 3u}) {
    // Each channel has a tone of its own.
    const auto tones = [&](double rate, std::size_t frames) {
      wav::sound made;
      made.rate = rate;
      made.channels = channels;
      for (std::size_t i = 0; i < frames * channels; ++i)
        made.samples.push_back(
            static_cast<float>(0.5 * std::sin(1000.0 * static_cast<double>(1 + i % channels) *
                                              static_cast<double>(i / channels) / rate)));
      return made;
    };
    REQUIRE(wav::save(here / "a.wav", tones(44100, 4410)));
    const auto song = wav::load(here / "a.wav", {.rate = 48000});
    REQUIRE(song);
    CHECK(song->form() == wav::sound(audio_sample::layout<3>{48000, channels}, 0).form());
    REQUIRE(song->frames() == 4800);
    const auto right = tones(48000, 4800);
    double off = 0;
    for (std::size_t i = 200 * channels; i < 4600 * channels; ++i)
      off = std::max(off, std::fabs(static_cast<double>(song->samples[i] - right.samples[i])));
    CHECK(off < 1e-6);
    // To its end, where the tone breaks off and so swings a little.
    for (std::size_t i = 4600 * channels; i < 4790 * channels; ++i)
      off = std::max(off, std::fabs(static_cast<double>(song->samples[i] - right.samples[i])));
    CHECK(off < 0.05);
  }
  const auto what = ramp(1000, 2);
  REQUIRE(wav::save(here / "a.wav", what));
  const auto same = wav::load(here / "a.wav", {.rate = 8000});
  REQUIRE(same);
  CHECK(same->samples == what.samples);
  CHECK(wav::load(here / "a.wav", {.rate = 0}) == refused(file_error::rate));
  CHECK(wav::load(here / "a.wav", {.rate = 3e6}) == refused(file_error::rate));
  CHECK(wav::load(here / "none.wav", {.rate = 8000}) == refused(file_error::not_found));
}
TEST_CASE("wav file: each thing that is in the way has its own name") {
  const folder here;
  CHECK(wav::load(here / "none.wav") == refused(file_error::not_found));
  CHECK(wav::open(here / "none.wav") == refused(file_error::not_found));
  fs::create_directory(here / "folder.wav");
  CHECK(wav::load(here / "folder.wav") == refused(file_error::cannot_read));
  put(here / "text.wav", "It was a dark and stormy night, and so on.");
  CHECK(wav::load(here / "text.wav") == refused(wav::error::signature));
  put(here / "empty.wav", "");
  CHECK(wav::load(here / "empty.wav") == refused(wav::error::truncated));
  CHECK(wav::save(here / "no/folder.wav", ramp(3)) == refused(file_error::cannot_write));
  CHECK(wav::create(here / "no/folder.wav", wav::mono(8000)) == refused(file_error::cannot_write));
}
#if defined(__linux__)
TEST_CASE("wav file: a file that the user may not read is there") {
  const folder here;
  put(here / "a.wav", "secret");
  fs::permissions(here / "a.wav", fs::perms::none);
  if (std::ifstream(here / "a.wav").is_open())
    SKIP("this user may read every file");
  CHECK(wav::load(here / "a.wav") == refused(file_error::cannot_read));
}
#endif
TEST_CASE("wav file: a sound that cannot be saved touches no file") {
  const folder here;
  put(here / "a.wav", "precious");
  auto odd = ramp(5, 2);
  odd.samples.pop_back();
  CHECK(wav::save(here / "a.wav", odd) == refused(file_error::partial_frame));
  odd.rate = 0.5;
  CHECK(wav::save(here / "a.wav", odd) == refused(file_error::form));
  CHECK(wav::create(here / "a.wav", wav::mono(0)) == refused(file_error::form));
  CHECK(content(here / "a.wav") == "precious" && here.count() == 1);
}
TEST_CASE("wav file: a file cut off is refused whole, given by blocks, and saved with a note") {
  const folder here;
  const auto what = ramp(9000);
  REQUIRE(wav::save(here / "a.wav", what, {.format = wav::pcm16}));
  fs::resize_file(here / "a.wav", 44 + 2 * 5000 + 1);
  CHECK(wav::load(here / "a.wav") == refused(wav::error::truncated));

  auto cut = wav::open(here / "a.wav");
  REQUIRE(cut);
  CHECK(cut->each_block(unchanged) == refused(wav::error::truncated));
  CHECK(cut->frames_read() == 5000);

  cut = wav::open(here / "a.wav");
  REQUIRE(cut);
  const auto saved = wav::save(here / "b.wav", *cut);
  REQUIRE(saved);
  CHECK(saved->cut_off && saved->frames == 5000);
  const auto back = wav::load(here / "b.wav");
  REQUIRE(back);
  CHECK(std::equal(back->samples.begin(), back->samples.end(), what.samples.begin()));
  CHECK(back->frames() == 5000);
}
TEST_CASE("wav file: a file goes through the program's function on its way to another") {
  const folder here;
  auto what = ramp(20000, 2);
  what.samples[7] = std::numeric_limits<float>::quiet_NaN();
  // The library writes no such sample; another program might.
  auto bytes = *wav::to_bytes(ramp(20000, 2));
  vtr::store_le32(bytes.data() + bytes.size() - 4, 0x7fc00000);
  put(here / "a.wav", {reinterpret_cast<const char*>(bytes.data()), bytes.size()});
  auto from = wav::open(here / "a.wav");
  REQUIRE(from);
  std::size_t blocks = 0;
  const auto saved =
      wav::save(here / "b.wav", *from, {.format = wav::pcm16}, [&](std::span<float> block) {
        for (float& sample : block)
          sample *= 0.5F;
        block[0] = std::numeric_limits<float>::infinity();
        ++blocks;
      });
  REQUIRE(saved);
  CHECK(blocks > 1 && saved->frames == 20000 && !saved->cut_off);
  CHECK(saved->replaced == blocks + 1); // the function's, and the one that was read
  const auto back = wav::load(here / "b.wav");
  REQUIRE(back);
  CHECK(std::fabs(back->samples[5] - what.samples[5] / 2) < 2.F / 32768);
}
TEST_CASE("wav file: a file is not written while it is read") {
  const folder here;
  REQUIRE(wav::save(here / "a.wav", ramp(100)));
  const auto before = content(here / "a.wav");
  auto from = wav::open(here / "a.wav");
  REQUIRE(from);
  CHECK(wav::save(here / "a.wav", *from, {}, unchanged) == refused(file_error::same_file));
  fs::create_directory(here / "folder");
  CHECK(wav::save(here / "folder/../a.wav", *from, {}, unchanged) ==
        refused(file_error::same_file));
  fs::remove(here / "folder");
  CHECK(content(here / "a.wav") == before && here.count() == 1);
  // Nor the part of a recording that a program has left.
  put(here / "b.wav.part", before);
  auto part = wav::open(here / "b.wav.part");
  REQUIRE(part);
  CHECK(wav::save(here / "b.wav", *part, {}, unchanged) == refused(file_error::same_file));
  CHECK(content(here / "b.wav.part") == before);
}
TEST_CASE(
    "wav file: a program that saves what it has loaded can ask whether that is the same file") {
  const folder here;
  REQUIRE(wav::save(here / "a.wav", ramp(100)));
  put(here / "b.wav.part", content(here / "a.wav"));
  fs::create_directory(here / "folder");
  CHECK(wav::replaces(here / "a.wav", here / "a.wav"));
  CHECK(wav::replaces(here / "folder/../a.wav", here / "a.wav"));
  CHECK(wav::replaces(here / "b.wav", here / "b.wav.part"));
  CHECK(!wav::replaces(here / "c.wav", here / "a.wav")); // one that is not there yet
  CHECK(!wav::replaces(here / "b.wav", here / "a.wav"));
  CHECK(!wav::replaces(here / "b.wav", here / "none.wav"));
  fs::remove(here / "folder");
}
TEST_CASE("wav file: what the program's function throws leaves the old file as it was") {
  const folder here;
  REQUIRE(wav::save(here / "a.wav", ramp(100)));
  put(here / "b.wav", "precious");
  auto from = wav::open(here / "a.wav");
  REQUIRE(from);
  bool thrown = false;
  try {
    (void)wav::save(here / "b.wav", *from, {},
                    [](std::span<float>) { throw std::runtime_error("enough"); });
  } catch (const std::runtime_error&) {
    thrown = true;
  }
  CHECK(thrown && content(here / "b.wav") == "precious" && here.count() == 2);
}
TEST_CASE("wav file: a recording takes its place when it is finished") {
  const folder here;
  put(here / "take.wav", "the last take");
  auto take = wav::create(here / "take.wav", wav::stereo(8000), {.format = wav::pcm16});
  REQUIRE(take);
  const auto what = ramp(3000, 2);
  REQUIRE(take->write(what.samples));
  CHECK(content(here / "take.wav") == "the last take" && fs::exists(here / "take.wav.part"));
  const auto saved = take->finish();
  REQUIRE(saved);
  CHECK(saved->frames == 3000 && here.count() == 1);
  CHECK(wav::load(here / "take.wav")->samples == what.samples);
}
TEST_CASE("wav file: a recording that is not finished stays beside its place") {
  const folder here;
  put(here / "take.wav", "the last take");
  const auto what = ramp(3000);
  {
    auto take = wav::create(here / "take.wav", wav::mono(8000));
    REQUIRE(take && take->write(what.samples));
    auto moved = std::move(*take);
    REQUIRE(moved.write(what.samples));
  }
  CHECK(content(here / "take.wav") == "the last take");
  const auto part = wav::load(here / "take.wav.part");
  REQUIRE(part);
  CHECK(part->frames() == 6000 && part->rate == 8000);
}
#if defined(__linux__)
TEST_CASE("wav file: on a disk that is full the old file is as it was") {
  if (!fs::exists("/dev/full"))
    SKIP("no /dev/full");
  const folder here;
  // The part goes to a disk that takes nothing: a small file fails only when it is closed.
  for (const std::size_t frames : {std::size_t{10}, std::size_t{100000}}) {
    put(here / "a.wav", "precious");
    fs::create_symlink("/dev/full", here / "a.wav.part");
    CHECK(wav::save(here / "a.wav", ramp(frames)) == refused(file_error::cannot_write));
    CHECK(content(here / "a.wav") == "precious" && here.count() == 1);
  }
  REQUIRE(wav::save(here / "b.wav", ramp(100000)));
  auto from = wav::open(here / "b.wav");
  REQUIRE(from);
  fs::create_symlink("/dev/full", here / "a.wav.part");
  CHECK(wav::save(here / "a.wav", *from, {}, unchanged) == refused(file_error::cannot_write));
  CHECK(content(here / "a.wav") == "precious");
}
#endif
