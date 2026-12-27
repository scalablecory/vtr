// A day of the clipboard on a simulated host. Anna puts a text there and Ben looks at it every two
// seconds, as the page does. Meanwhile somebody takes the machine's network adapter away, and adds
// another one ten seconds later.
#include "clipboard.hpp"
#include "visitor.hpp"

#include <cstdio>
#include <vtr/hyperv_board/testing/board.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net_config/machine.hpp>

using vtr::time::seconds;

namespace {

int second_of(vtr::exec::executor& loop) {
  return static_cast<int>((loop.now() - vtr::time::instant{}).ns / seconds(1).ns);
}

vtr::task<void> put_once(visitor& anna, vtr::exec::executor& loop) {
  (void)co_await loop.sleep_until(vtr::time::instant{} + seconds(15));
  const auto answer =
      co_await anna.put_text("clip.local", R"({"text": "minutes: https://wiki.example/42"})");
  std::printf("%2d s, Anna: %s\n", second_of(loop), answer ? "it is there" : "no answer");
}

// Says what it sees when that is something else than two seconds before.
vtr::task<void> look_often(visitor& ben, vtr::exec::executor& loop, vtr::io::cancel_token stop) {
  std::string before = "nothing yet";
  (void)co_await loop.sleep_until(vtr::time::instant{} + seconds(12), stop);
  while (co_await loop.sleep_for(seconds(2), stop)) {
    const auto answer = co_await ben.read_text("clip.local");
    const std::string now = answer ? answer->substr(answer->find("\r\n\r\n") + 4) : "no answer";
    if (now != before)
      std::printf("%2d s, Ben: %s\n", second_of(loop), now.c_str());
    before = now;
  }
}

} // namespace

// guide: day
int main() {
  vtr::net::testing::office office;
  hv::testing::board board(office);
  visitor anna(office, "anna", 20), ben(office, "ben", 21);
  vtr::io::cancel_source evening;
  office.loop.spawn(put_once(anna, office.loop));
  office.loop.spawn(look_often(ben, office.loop, evening.token()));

  board.after(seconds(30), [&] { board.take_adapter(); });
  board.after(seconds(40), [&] { board.add_adapter(); }); // with another address
  board.after(seconds(70), [&] { board.power.ask(); });   // "Shut Down"

  {
    vtr::net::machine net(board, {.hostname = "clip"});
    const auto wish = vtr::net::run(net, [&](auto& on) { return share_clipboard(on, board.vm()); });
    std::puts(wish == hv::power_wish::off ? "switching off" : "starting again");
  }
  for (const std::string& line : board.told())
    std::printf("the machine: %s\n", line.c_str());
  for (visitor* each : {&anna, &ben})
    each->leave();
  office.finish(evening);
}
// guide: end
