// The log library (decision 0108 items 20 to 23): records with typed fields, per-core
// rings, static fan-out to sinks, compile-time filtering. This header gathers the logger,
// the text formatting and the console sink; the drain task is vtr/log/drain.hpp and the
// recording sink vtr/log/recording.hpp.
#pragma once

#include <vtr/log/console.hpp>
#include <vtr/log/logger.hpp>
#include <vtr/log/text.hpp>
