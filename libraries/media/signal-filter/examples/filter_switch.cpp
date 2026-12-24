// Changes a filter while a tone runs through it, in three ways, and measures the bump.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vtr/signal_filter/section.hpp>

namespace filter = vtr::signal_filter;

// Low-pass filters at 200 Hz and at 2 kHz, for 48000 samples a second.
constexpr filter::section_coefficients dark{0.000168132, 0.000336264, 0.000168132, -1.962978,
                                            0.963651};
constexpr filter::section_coefficients bright{0.0144014, 0.0288028, 0.0144014, -1.632993, 0.690599};

enum class change { keep_state, start_again, project };

// The largest step from one output sample to the next, from shortly before the change on.
double largest_step(change how) {
  filter::section_coefficients now = dark;
  filter::section_state state;
  filter::section_history history;
  double last = 0, step = 0;
  for (int i = 0; i < 9600; ++i) {
    if (i == 4800) {
      now = bright;
      if (how == change::start_again)
        state = {};
      // guide: project
      if (how == change::project)
        state = project_state(now, history).value_or(filter::section_state{});
      // guide: end
    }
    // guide: record
    const double sample = std::sin(0.013 * i);
    const double output = advance(now, state, sample).value_or(0);
    record(history, sample, output);
    // guide: end
    if (i >= 4700)
      step = std::max(step, std::fabs(output - last));
    last = output;
  }
  return step;
}

int main() {
  std::printf("the state as it was    %.3f\n", largest_step(change::keep_state));
  std::printf("a state of zero        %.3f\n", largest_step(change::start_again));
  std::printf("the state projected    %.3f\n", largest_step(change::project));
}
