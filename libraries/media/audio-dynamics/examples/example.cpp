#include <vtr/audio_dynamics/band.hpp>
int main() { return vtr::audio_dynamics::prepare(48000).has_value() ? 0 : 1; }
