// A robot that paints a floor: from each tile it goes on to the four beside it. That needs a
// little of the stack for every tile, and a hall has too many.
#include <vtr/coro/task.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/riscv/riscv.hpp>
#include <vtr/time/time.hpp>

namespace {

constexpr int hall = 64; // tiles along a wall
bool painted[hall][hall];

int paint(int row, int column, int size) { // NOLINT(misc-no-recursion): the bug
  if (row < 0 || column < 0 || row == size || column == size || painted[row][column])
    return 0;
  painted[row][column] = true;
  int tiles = 1;
  tiles += paint(row + 1, column, size);
  tiles += paint(row - 1, column, size);
  tiles += paint(row, column + 1, size);
  tiles += paint(row, column - 1, size);
  return tiles;
}

} // namespace

vtr::task<void> dry(vtr::exec::executor& executor) {
  co_await executor.sleep_for(vtr::time::seconds(1));
  vtr::riscv::print("robot: it is dry\n");
}

void paint_floors() {
  vtr::riscv::print("robot: a room of %d tiles\n", paint(0, 0, 8));

  vtr::riscv::timer_clock clock;
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  vtr::riscv::idle_source idle; // stops the processor until the next interrupt
  vtr::exec::run(executor, dry(executor), idle);

  for (auto& row : painted)
    for (bool& tile : row)
      tile = false;
  vtr::riscv::print("robot: a hall of %d tiles\n", paint(0, 0, hall));
}
