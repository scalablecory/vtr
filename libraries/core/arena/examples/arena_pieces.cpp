// A cinema's booking: a struct, its text and its seats, side by side in one arena.
#include <cstdio>
#include <span>
#include <string_view>
#include <vtr/arena/arena_from.hpp>

using namespace vtr;

// guide: booking
struct booking {
  std::string_view film;
  std::span<int> seats;
};

booking* book(alloc::arena& notes, std::string_view film, int first_seat, std::size_t people) {
  const std::string_view title = notes.copy(film); // the caller's text may change now
  const std::span<int> seats = notes.make_array<int>(people);
  for (int& seat : seats)
    seat = first_seat++;
  return notes.make<booking>(title, seats);
}
// guide: end

int main() {
  auto notes = alloc::arena_from(alloc::default_heap);
  const booking* const ours = book(notes, "Metropolis", 41, 3);
  std::printf("%.*s:", static_cast<int>(ours->film.size()), ours->film.data());
  for (const int seat : ours->seats)
    std::printf(" %d", seat);
  std::printf("\n");
}
