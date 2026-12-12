#include <vtr/signal_envelope/envelope.hpp>
int main() { return vtr::signal_envelope::smoothing::prepare(48000, .02).has_value() ? 0 : 1; }
