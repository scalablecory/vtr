#include "app.hpp"
#include "config.hpp"
#include "meter.hpp"
#include <cstdio>
#include <cstdlib>
#include <memory>

namespace {
const char* diagnostic(wav_app::error code) noexcept {
  using e = wav_app::error;
  switch (code) {
  case e::config:
    return "invalid configuration";
  case e::read:
    return "input read failed";
  case e::write:
    return "output write failed";
  case e::truncated:
    return "input WAV is truncated";
  case e::malformed_wav:
    return "unsupported or malformed WAV layout";
  case e::unsupported_rate:
    return "sample rate must be between 10 kHz and 192 kHz";
  case e::movement_channels:
    return "a movement takes up to 32 channels; set movement = 0";
  case e::storage:
    return "insufficient caller workspace";
  case e::design:
    return "invalid filter setting (check band frequency, Q and gain)";
  case e::process:
    return "filter result is nonfinite or outside float32 range";
  case e::conversion:
    return "sample conversion rejected a nonfinite value or output overrange";
  case e::size_overflow:
    return "output cannot be represented in classic RIFF/WAVE";
  case e::trailing_data:
    return "input has bytes beyond the declared RIFF extent";
  }
  return "unknown processing error";
}
const char* diagnostic(const wav_app::failure& failure) noexcept {
  if (failure.source == wav_app::origin::observer)
    return "audio metering failed";
  return diagnostic(failure.code);
}
const char* cause(vtr::audio_dynamics::error e) noexcept {
  using code = vtr::audio_dynamics::error;
  switch (e) {
  case code::invalid_parameter:
    return "invalid control or timing";
  case code::design:
    return "band design failed";
  case code::size_overflow:
    return "workspace size overflow";
  case code::storage:
    return "insufficient workspace";
  case code::invalid_groups:
    return "invalid channel groups";
  case code::alias:
    return "overlapping buffers";
  case code::unbound:
    return "processor not bound";
  case code::malformed_frame:
    return "incomplete audio frame";
  case code::nonfinite_input:
    return "nonfinite input";
  case code::invalid_state:
    return "invalid processing state";
  case code::overflow:
    return "arithmetic overflow";
  }
  return "unknown dynamics failure";
}
const char* cause(vtr::audio_process::error e) noexcept {
  using code = vtr::audio_process::error;
  switch (e) {
  case code::unbound:
    return "processor not bound";
  case code::invalid_parameter:
    return "invalid processing setting";
  case code::size_overflow:
    return "workspace size overflow";
  case code::short_storage:
    return "insufficient workspace";
  case code::alias:
    return "overlapping buffers";
  case code::invalid_coefficients:
    return "invalid filter coefficients";
  case code::malformed_view:
    return "incomplete audio frame";
  case code::nonfinite_input:
    return "nonfinite input";
  case code::arithmetic_overflow:
    return "arithmetic overflow";
  case code::output_overflow:
    return "output outside float32 range";
  case code::stage_failure:
    return "connected filter failed";
  }
  return "unknown filter failure";
}
void detail(const wav_app::failure& failure) noexcept {
  if (failure.filter)
    std::fprintf(stderr, "filter: %s; channel=%zu section=%zu\n", cause(failure.filter->code),
                 failure.filter->channel, failure.filter->section);
  if (failure.dynamics)
    std::fprintf(stderr, "dynamics: %s; stage=%zu channel=%zu group=%zu\n",
                 cause(failure.dynamics->code), failure.stage.value_or(0),
                 failure.dynamics->channel, failure.dynamics->group);
}
struct io_file {
  std::FILE* file;
  std::expected<std::size_t, int> read(std::span<std::byte> bytes) {
    const auto n = std::fread(bytes.data(), 1, bytes.size(), file);
    if (std::ferror(file))
      return std::unexpected(1);
    return n;
  }
  std::expected<std::size_t, int> write(std::span<const std::byte> bytes) {
    const auto n = std::fwrite(bytes.data(), 1, bytes.size(), file);
    if (std::ferror(file))
      return std::unexpected(1);
    return n;
  }
};
struct free_memory {
  template <class T>
  void operator()(T* p) const {
    std::free(p);
  }
};
struct close_file {
  void operator()(std::FILE* p) const {
    if (p)
      std::fclose(p);
  }
};
template <class T>
auto allocate(std::size_t n) {
  if (!n)
    return std::unique_ptr<T, free_memory>{};
  return std::unique_ptr<T, free_memory>(n > std::numeric_limits<std::size_t>::max() / sizeof(T)
                                             ? nullptr
                                             : static_cast<T*>(std::calloc(n, sizeof(T))));
}
} // namespace
int main(int argc, char** argv) {
  const bool report_meter = argc == 5 && std::string_view(argv[4]) == "--meter";
  if (argc != 4 && !report_meter) {
    std::fprintf(stderr, "usage: contour_wav INPUT.wav OUTPUT.wav CONFIG.txt [--meter]\n");
    return 2;
  }
  using file_ptr = std::unique_ptr<std::FILE, close_file>;
  file_ptr config_file(std::fopen(argv[3], "rb"));
  if (!config_file) {
    std::perror("config");
    return 1;
  }
  std::array<char, 65537> text{};
  const auto length = std::fread(text.data(), 1, text.size(), config_file.get());
  if (std::ferror(config_file.get()) || length == text.size()) {
    std::fprintf(stderr, "config exceeds 64 KiB or cannot be read\n");
    return 1;
  }
  const auto capacity =
      1 + static_cast<std::size_t>(
              std::count(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(length), '\n'));
  auto bands = allocate<wav_app::band>(capacity);
  if (!bands) {
    std::fprintf(stderr, "band allocation failed\n");
    return 1;
  }
  auto config = wav_app::parse({text.data(), length}, {bands.get(), capacity});
  if (!config) {
    std::fprintf(stderr, "%s\n", diagnostic(config.error()));
    return 1;
  }
  file_ptr input(std::fopen(argv[1], "rb"));
  if (!input) {
    std::perror("input");
    return 1;
  }
  io_file source{input.get()};
  auto reader = wav_app::inspect(source);
  if (!reader) {
    std::fprintf(stderr, "%s\n", diagnostic(reader.error()));
    return 1;
  }
  const auto channels = reader->info().channels;
  const auto count = config->bands.size() + wav_app::own_sections;
  auto co = allocate<vtr::signal_filter::section_coefficients>(count);
  auto size = vtr::audio_process::requirements(channels, count);
  if (!co || !size) {
    std::fprintf(stderr, "coefficient storage unavailable\n");
    return 1;
  }
  const auto prepared = wav_app::prepare(reader->info(), *config, {co.get(), count});
  if (!prepared) {
    std::fprintf(stderr, "%s\n", diagnostic(prepared.error()));
    detail(prepared.error());
    return 1;
  }
  auto states = allocate<vtr::signal_filter::section_state>(size->states);
  auto scratch = allocate<double>(size->scratch);
  const auto samples_count = std::size_t{256} * channels, bytes_count = samples_count * 8;
  auto samples = allocate<float>(samples_count);
  const auto plain_count = wav_app::mixes_moved(*config) ? samples_count : 0;
  auto plain = allocate<float>(plain_count);
  auto bytes = allocate<std::byte>(bytes_count);
  const bool dynamics = wav_app::dynamics_enabled(*config);
  const auto dynamic_size = vtr::audio_dynamics::requirements(channels);
  if (!dynamic_size) {
    std::fprintf(stderr, "dynamics storage size overflow\n");
    return 1;
  }
  auto dynamic_states =
      allocate<vtr::signal_filter::section_state>(dynamics ? dynamic_size->band_states : 0);
  auto dynamic_groups =
      allocate<vtr::audio_dynamics::group_state>(dynamics ? dynamic_size->groups : 0);
  auto dynamic_bands = allocate<double>(dynamics ? dynamic_size->band_scratch : 0);
  auto dynamic_energy = allocate<double>(dynamics ? dynamic_size->energy_scratch : 0);
  auto dynamic_links =
      allocate<vtr::audio_dynamics::group_geometry>(dynamics ? dynamic_size->link_groups : 0);
  if (!states || !scratch || !samples || !bytes || (plain_count && !plain)) {
    std::fprintf(stderr, "working storage allocation failed\n");
    return 1;
  }
  if (dynamics &&
      (!dynamic_states || !dynamic_groups || !dynamic_bands || !dynamic_energy || !dynamic_links)) {
    std::fprintf(stderr, "dynamics allocation failed\n");
    return 1;
  }
  // Exclusive creation also rejects aliases/hardlinks of input without truncation.
  std::FILE* output = std::fopen(argv[2], "wbx");
  if (!output) {
    std::perror("output (must be new)");
    return 1;
  }
  io_file sink{output};
  const wav_app::workspace workspace{
      .states = {states.get(), size->states},
      .scratch = {scratch.get(), size->scratch},
      .samples = {samples.get(), samples_count},
      .bytes = {bytes.get(), bytes_count},
      .dynamics_states = {dynamic_states.get(), dynamics ? dynamic_size->band_states : 0},
      .dynamics_groups = {dynamic_groups.get(), dynamics ? dynamic_size->groups : 0},
      .dynamics_bands = {dynamic_bands.get(), dynamics ? dynamic_size->band_scratch : 0},
      .dynamics_energy = {dynamic_energy.get(), dynamics ? dynamic_size->energy_scratch : 0},
      .dynamics_links = {dynamic_links.get(), dynamics ? dynamic_size->link_groups : 0},
      .plain = {plain.get(), plain_count}};
  auto meter_state = allocate<vtr::audio_meter::channel_state>(report_meter ? channels : 0);
  vtr::audio_meter::processor meter;
  std::optional<vtr::audio_meter::fault> meter_fault;
  std::expected<void, wav_app::failure> result;
  if (report_meter && (!meter_state || !meter.bind(channels, {meter_state.get(), channels})))
    result = std::unexpected(wav_app::error::storage);
  else if (report_meter)
    result = wav_app::render(source, sink, *reader, *config, {co.get(), count}, workspace,
                             wav_app::meter_observer{meter, meter_fault});
  else
    result = wav_app::render(source, sink, *reader, *config, {co.get(), count}, workspace);
  const bool closed = std::fclose(output) == 0;
  if (!result || !closed) {
    std::fprintf(stderr, "%s\n", result ? "output close failed" : diagnostic(result.error()));
    if (!result)
      detail(result.error());
    if (meter_fault)
      std::fprintf(stderr, "meter failure: code=%u channel=%zu\n",
                   static_cast<unsigned>(meter_fault->code), meter_fault->channel);
    if (std::remove(argv[2]) == 0)
      std::fprintf(stderr, "incomplete output removed\n");
    else
      std::fprintf(stderr, "could not remove incomplete output: %s\n", argv[2]);
    return 1;
  }
  std::fprintf(stderr, "Wrote %u Hz, %u channels\n", reader->info().sample_rate, channels);
  if (report_meter)
    for (std::size_t channel = 0; channel < channels; ++channel) {
      const auto reading = meter.read(channel);
      if (!reading) {
        std::fprintf(stderr, "meter reading failed\n");
        return 1;
      }
      const auto& r = *reading;
      std::fprintf(stderr,
                   "meter pre-encoding channel=%zu count=%llu peak=%.17g dc=%.17g rms=%.17g "
                   "over_unity=%llu sample_peak_gain=%.17g\n",
                   channel, static_cast<unsigned long long>(r.count), r.sample_peak, r.dc, r.rms,
                   static_cast<unsigned long long>(r.over_unity),
                   r.sample_peak > 1 ? 1 / r.sample_peak : 1);
    }
  return 0;
}
