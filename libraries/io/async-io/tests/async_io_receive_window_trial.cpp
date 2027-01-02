// The trial of the receive window that follows its reader (decision 0297, step 1): uploads in
// virtual time, beside windows that never change. It prints its tables; the checks say what
// must stay true of them.
#include "upload_model.hpp"

#include <cstdio>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using upload_model::conditions;
using upload_model::outcome;

namespace {

constexpr std::int64_t upload_bytes = 100'000'000;
constexpr std::int64_t first_window = io::receive_window::first_window;

outcome follow(const conditions& c) { return upload_model::run(c, upload_model::following{}); }

// The fastest of the windows that never change: the smallest of those within 1 % of it.
struct best_fixed {
  outcome of;
  std::int64_t size = 0;
};
best_fixed best_of(const conditions& c) {
  outcome all[6];
  double fastest = 0;
  for (int i = 0; i < 6; ++i) { // 64 KiB to 64 MiB
    all[i] = upload_model::run(c, upload_model::fixed(first_window << (2 * i)));
    fastest = std::max(fastest, all[i].bytes_per_second);
  }
  int best = 0;
  while (all[best].bytes_per_second < 0.99 * fastest)
    ++best;
  return {all[best], first_window << (2 * best)};
}

double mb(double bytes) { return bytes / 1e6; }
double mb(std::int64_t bytes) { return static_cast<double>(bytes) / 1e6; }
double seconds(const conditions& c, const outcome& of) {
  return static_cast<double>(c.bytes) / of.bytes_per_second;
}

enum class reader { keeps_up, slow, stops };
constexpr const char* reader_names[] = {"keeps up", "5 MB/s", "stops 1 s"};
enum class losses { none, yields, goes_on };
constexpr const char* loss_names[] = {"none", "1 %", "1 %, goes on"};

conditions upload_with(std::int64_t megabits, int milliseconds, losses lost, reader who) {
  conditions c;
  c.bits_per_second = megabits * 1'000'000;
  c.round_trip = time::milliseconds(milliseconds);
  c.bytes = upload_bytes;
  c.lost = lost == losses::none ? 0 : 0.01;
  c.yields = lost != losses::goes_on;
  if (who == reader::slow)
    c.read_per_second = 5'000'000;
  if (who == reader::stops)
    c.reader_stops = time::seconds(1);
  return c;
}

// One row: MB/s and the most MB that lay unread.
void row(std::int64_t megabits, int milliseconds, losses lost, reader who) {
  const conditions c = upload_with(megabits, milliseconds, lost, who);
  const outcome small = upload_model::run(c, upload_model::fixed(16 * 1024));
  const outcome ours = follow(c);
  const best_fixed best = best_of(c);
  std::printf("| %d Mbit/s | %d ms | %s | %.2f | %.2f | %.2f (%d KiB) | %.2f | %.2f |\n",
              static_cast<int>(megabits), milliseconds, loss_names[static_cast<int>(lost)],
              mb(small.bytes_per_second), mb(ours.bytes_per_second), mb(best.of.bytes_per_second),
              static_cast<int>(best.size / 1024), mb(ours.most_unread), mb(best.of.most_unread));

  // As fast as the best, but for the doublings from 64 KiB: some ten round trips, twice as
  // many where each waits for what was lost. The best window for a reader that stops holds all
  // that comes meanwhile; ours is to lose that second, and no more.
  double allowed = seconds(c, best.of);
  if (who == reader::stops)
    allowed =
        1 + seconds(c, best_of(upload_with(megabits, milliseconds, lost, reader::keeps_up)).of);
  const double doublings = (lost == losses::none ? 10 : 20) * milliseconds / 1e3;
  CHECK(seconds(c, ours) <= 1.1 * allowed + doublings);
  CHECK(ours.bytes_per_second >= 0.99 * small.bytes_per_second);

  CHECK(ours.most_unread <= ours.most_window + upload_model::segment);
  if (lost == losses::none && who == reader::keeps_up)
    CHECK_EQ(ours.most_unread, upload_model::segment);
  if (lost == losses::none && who == reader::slow)
    CHECK(ours.most_unread <=
          std::max(first_window + 16 * 1024, std::int64_t{10'000} * milliseconds));
}

void table(reader who) {
  std::printf("\nA reader that %s:\n| Line | Round trip | Lost | 16 KiB | Follows | Best fixed | "
              "Unread, follows | Unread, best |\n|---|---|---|---|---|---|---|---|\n",
              reader_names[static_cast<int>(who)]);
  for (const std::int64_t megabits : {100, 1000})
    for (const int milliseconds : {1, 20, 150})
      for (const losses lost : {losses::none, losses::yields, losses::goes_on})
        row(megabits, milliseconds, lost, who);
}

} // namespace

TEST_CASE("receive window trial: a reader that keeps up") { table(reader::keeps_up); }
TEST_CASE("receive window trial: a reader that takes 5 MB/s") { table(reader::slow); }
TEST_CASE("receive window trial: a reader that stops for a second") { table(reader::stops); }

TEST_CASE("receive window trial: a peer that answers late looks far away") {
  std::printf("\n| Reader | Answers after | MB/s | Largest window | Most unread |\n"
              "|---|---|---|---|---|\n");
  for (const reader who : {reader::keeps_up, reader::slow, reader::stops})
    for (const int late : {0, 100, 500}) {
      conditions c = upload_with(1000, 1, losses::none, who);
      c.held_back = time::milliseconds(late);
      const outcome ours = follow(c);
      std::printf("| %s | %d ms | %.2f | %.2f | %.2f |\n", reader_names[static_cast<int>(who)],
                  late, mb(ours.bytes_per_second), mb(ours.most_window), mb(ours.most_unread));
      // It costs memory only where the program stops reading.
      if (who == reader::keeps_up)
        CHECK_EQ(ours.most_unread, upload_model::segment);
      if (who == reader::slow)
        CHECK(ours.most_unread <= std::max(first_window + 16 * 1024, std::int64_t{10'000} * late));
    }
}

TEST_CASE("receive window trial: a sender that pauses by itself") {
  std::printf("\n| Line | Round trip | Writes | Pauses | Measured / true | Largest window, KB | "
              "told the round trip, KB |\n|---|---|---|---|---|---|---|\n");
  for (const std::int64_t megabits : {100, 1000})
    for (const int milliseconds : {1, 20, 150})
      for (const std::int64_t piece : {10'000, 100'000, 1'000'000, 0})
        for (const int pauses : {1, 5}) {
          if (piece == 0 && pauses != 1)
            continue;
          conditions c = upload_with(megabits, milliseconds, losses::none, reader::keeps_up);
          c.bytes = piece == 0 ? upload_bytes : std::min(upload_bytes, 200 * piece);
          c.written_at_once = piece;
          c.pause = piece == 0 ? time::duration{} : c.round_trip * pauses;
          const outcome ours = follow(c);
          const outcome told = upload_model::run(c, upload_model::following(c.round_trip));
          const double measured =
              static_cast<double>(ours.round_trip.ns) / static_cast<double>(c.round_trip.ns);
          std::printf("| %d Mbit/s | %d ms | %d KB | %d ms | %.2f | %.0f | %.0f |\n",
                      static_cast<int>(megabits), milliseconds, static_cast<int>(piece / 1000),
                      static_cast<int>(c.pause.count_ms()), measured,
                      static_cast<double>(ours.most_window) / 1e3,
                      static_cast<double>(told.most_window) / 1e3);
          CHECK(measured >= 0.999); // never too short
        }
}
