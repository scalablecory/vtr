// The runs of one load: the server's warm-up, short looks at one rate, and all runs with their
// table.
#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "kept_work.hpp"
#include "options.hpp"
#include "report.hpp"
#include "run_watch.hpp"
#include "scenario.hpp"
#include "warm_up.hpp"

namespace load {

// To the person, of what went wrong.
void complain(const std::string& text);

// Puts the load on the server until it is steady (warm_up.hpp). Throws: what a thread threw;
// std::system_error for a thread that the system does not give.
[[nodiscard]] warmth warm(const options& what, const bench& on);

// One run of all threads, to look for a rate, measured after `settles` seconds of the same load:
// its connections are new, and the server that warmed up has to get used to them. Up to three
// times, until a machine tells its work in time; what else was wrong with a try that was made again
// is in outcome::dropped. Throws: as warm(); std::runtime_error, with a line
// for the person, when it asked for more cold sessions of the shop than there are.
[[nodiscard]] outcome one_look(const options& look, const bench& on, std::uint64_t seed,
                               std::uint32_t settles);

// Whether the server's processes can have done the work of this run.
[[nodiscard]] bool believable(const options& what, const outcome& one);

// Why nobody can say how many processors the server was given, by its threads of now; empty when
// they are those of the start, or the person has said it.
[[nodiscard]] std::string odd_processors(const options& what, const bench& on);

// What the shop's databases hold now. Throws: std::runtime_error, with a line for the person, when
// they cannot be asked.
[[nodiscard]] shop_counts counts();

// Why the sessions that are left are not enough for all runs at this rate; empty when they are.
// The warm-up of `logout` needs them too: `warms` are its seconds, when it is still to come. It
// may last for longer.
[[nodiscard]] std::string too_few_cold(const options& what, const scenario* mix, double rate,
                                       std::uint32_t warms);

// All runs of one load, and their table. Nothing when no right answer came. Throws: as one_look();
// std::runtime_error, with a line for the person, when there are too few cold sessions.
[[nodiscard]] std::optional<share_result> measure_runs(const options& what, const bench& on);

} // namespace load
