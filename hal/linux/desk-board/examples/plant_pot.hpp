// A plant pot in the network: it says whether it is thirsty, and it can be watered.
// plant_pot_first.cpp is its main on a desk, and plant_pot_image.cpp the one on its board.
#pragma once

#include <string_view>
#include <vtr/net/run.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/net_config/name_on_machine.hpp>
#include <vtr/web/found_as.hpp>
#include <vtr/web/serve.hpp>

namespace web = vtr::web;

struct plant_pot {
  int water = 20; // percent: a real pot asks its sensor
};

inline std::string_view look(const plant_pot& pot) {
  return pot.water < 30 ? "I am thirsty\n" : "I am fine\n";
}
inline web::no_content_t pour(plant_pot& pot) { // and turns on its pump
  pot.water = 60;
  return web::no_content();
}
struct pot_api : web::routes<web::get<"/", look>, web::put<"/water", pour>> {};

// The whole device, on any board, until the board is switched off.
void run_plant_pot(auto& board) {
  plant_pot pot;
  vtr::net::machine net(board, {.hostname = "pot"});
  vtr::net::run(net, [&](auto& on) {
    return web::serve<pot_api>(on, pot, web::port{80}, web::from_everywhere{}, web::found_as{"pot"},
                               board.off());
  });
}
