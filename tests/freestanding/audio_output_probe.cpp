// The portable audio-output contract and atomic callback admission compile without hosted services.
#include <vtr/audio_output/backend_support/callback_gate.hpp>
#include <vtr/audio_output/output.hpp>

static_assert(sizeof(vtr::audio_output::request) == 12);

bool audio_output_probe() {
  vtr::audio_output::backend_support::callback_gate gate;
  if (!gate.begin())
    return false;
  gate.request_stop();
  gate.end();
  return !gate.begin();
}
