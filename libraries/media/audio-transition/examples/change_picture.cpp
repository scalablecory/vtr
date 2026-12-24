// Draws a change from one effect to another, all at once and faded, as an SVG picture on a
// card of its own, so that it reads the same on a light page and on a dark one.
#include <array>
#include <cmath>
#include <cstdio>
#include <vector>
#include <vtr/audio_transition/processor.hpp>
#include <vtr/filter_design/design.hpp>

namespace audio = vtr::audio_process;
namespace change = vtr::audio_transition;
using bank = audio::basic_cascade<audio::no_stage, double>;

constexpr int rate = 48000, press = 1498, first = 1000, last = 2120;

void draw(const char* name, const char* color, int middle, const std::vector<float>& sound) {
  std::printf("<text x=\"24\" y=\"%d\">%s</text>\n"
              "<polyline fill=\"none\" stroke=\"%s\" stroke-width=\"2\" points=\"",
              middle - 62, name, color);
  for (int i = first; i < last; i += 2)
    std::printf("%.1f,%.1f ", 24 + (i - first) * 0.5, middle - 50 * double(sound[i]));
  std::puts("\"/>");
}

int main() {
  // One turns the bass down, the other up.
  const auto less = vtr::filter_design::peaking(rate, 230, 0.5, -14),
             more = vtr::filter_design::peaking(rate, 230, 0.5, 6);
  if (!less || !more)
    return 1;
  std::vector<float> note(last), at_once(last), faded(last);
  for (int i = 0; i < last; ++i)
    note[i] = float(0.45 * std::sin(0.03 * i + 0.65));

  for (const bool fade : {false, true}) {
    bank thin, full;
    std::array<audio::section_state, 1> thin_state, full_state;
    std::array<double, 1> thin_scratch, full_scratch, from, to;
    change::processor<bank> player;
    if (!thin.bind({&*less, 1}, 1, {thin_state, thin_scratch}) ||
        !full.bind({&*more, 1}, 1, {full_state, full_scratch}) || !player.bind(thin, 1, {from, to}))
      return 1;
    auto& out = fade ? faded : at_once;
    const auto before = std::span(note).first(press), after = std::span(note).subspan(press);
    if (player.process(before, out).why == audio::reason::failed)
      return 1;
    if (fade && !player.transition_to(full, {.fade_frames = 384, .warmup_frames = 96}))
      return 1;
    if (!fade && !player.bind(full, 1, {from, to})) // the other effect, from its beginning
      return 1;
    if (player.process(after, std::span(out).subspan(press)).why == audio::reason::failed)
      return 1;
  }

  std::puts("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 610 310\" width=\"610\" "
            "font-family=\"sans-serif\" font-size=\"14\" fill=\"#24292f\">\n"
            "<rect width=\"610\" height=\"310\" rx=\"8\" fill=\"#f3f4f6\"/>");
  std::printf("<path d=\"M%.1f 20V290\" stroke=\"#8b949e\" stroke-dasharray=\"4 4\"/>\n",
              24 + (press - first) * 0.5);
  draw("changed all at once", "#f47230", 96, at_once);
  draw("faded, in a hundredth of a second", "#257de0", 236, faded);
  std::puts("</svg>");
}
