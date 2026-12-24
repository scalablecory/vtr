// Two players, two buttons, two lamps: who was first? rp1_quiz.cpp plays it on a model of the
// Pi 5's I/O chip, rp1_quiz_pi5.cpp has the lines for a board.
#pragma once

#include <vtr/coro/task.hpp>
#include <vtr/gpio/edge.hpp>
#include <vtr/gpio/gpio.hpp>
#include <vtr/io/cancel.hpp>

namespace quiz {

struct question {
  const char* winner = nullptr;
  int playing = 0;               // who still waits
  vtr::io::cancel_source solved; // ends the wait of whoever was slower
};

// The button connects its pin to ground, so pressed is low.
vtr::task<void> player(const char* name, vtr::gpio::edge_input auto& button,
                       vtr::gpio::digital_output auto& lamp, question& now) {
  ++now.playing;
  if (button.arm(vtr::gpio::edge::falling)) {
    const auto pressed = co_await button.wait_edge(now.solved.token());
    if (pressed && now.winner == nullptr) {
      now.winner = name;
      lamp.write(true);
      now.solved.request_cancel();
    }
  }
  --now.playing;
}

} // namespace quiz
