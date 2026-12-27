// A day of the clipboard on a simulated host. Anna puts a text there and Ben looks at it every two
// seconds, as the page does. Meanwhile somebody takes the machine's network adapter away, and adds
// another one ten seconds later.
#include "clipboard.hpp"

#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <vtr/hyperv_board/testing/board.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/net_config/testing/neighbor.hpp>

using vtr::net::testing::neighbor;
using vtr::time::seconds;

namespace {

int second_of(vtr::exec::executor& loop) {
  return static_cast<int>((loop.now() - vtr::time::instant{}).ns / seconds(1).ns);
}

// What a browser sends, for the text of http://clip.local.
constexpr const char* read_text = "GET /text HTTP/1.1\r\nHost: clip.local\r\n"
                                  "Connection: close\r\n\r\n";
constexpr const char* put_text = "PUT /text HTTP/1.1\r\nHost: clip.local\r\n"
                                 "Content-Type: application/json\r\nContent-Length: 44\r\n"
                                 "Connection: close\r\n\r\n"
                                 R"({"text": "minutes: https://wiki.example/42"})";

vtr::task<void> put_once(neighbor& anna, vtr::exec::executor& loop) {
  (void)co_await loop.sleep_until(vtr::time::instant{} + seconds(15));
  const auto answer = co_await anna.ask("clip.local", 80, put_text);
  const bool taken = answer && answer->starts_with("HTTP/1.1 204");
  std::printf("%2d s, Anna: %s\n", second_of(loop), taken ? "it is there" : "it was not taken");
}

// Says what it sees when that is something else than two seconds before.
vtr::task<void> look_often(neighbor& ben, vtr::exec::executor& loop, vtr::io::cancel_token stop) {
  std::string before = "nothing yet";
  (void)co_await loop.sleep_until(vtr::time::instant{} + seconds(12), stop);
  while (co_await loop.sleep_for(seconds(2), stop)) {
    const auto answer = co_await ben.ask("clip.local", 80, read_text);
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
  auto &anna = office.add_neighbor("anna"), &ben = office.add_neighbor("ben");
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
  office.finish(evening);
}
// guide: end
