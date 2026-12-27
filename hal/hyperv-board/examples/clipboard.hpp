// A clipboard for everybody in a network: a page, http://clip.local, on which one computer puts a
// text and the others take it. It runs on a virtual machine that has nothing else on it
// (clipboard_image.cpp), and on a simulated one (clipboard_day.cpp).
#pragma once

#include "clipboard_page.hpp"

#include <cstddef>
#include <string_view>
#include <variant>
#include <vtr/exec/when_any.hpp>
#include <vtr/hyperv/guest.hpp>
#include <vtr/hyperv/shutdown.hpp>
#include <vtr/json/bounded.hpp>
#include <vtr/net_config/name_on_machine.hpp>
#include <vtr/web/found_as.hpp>
#include <vtr/web/html.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/serve.hpp>

namespace hv = vtr::hyperv;
namespace web = vtr::web;

struct clipboard {
  static constexpr std::size_t most = 32 * 1024; // bytes of a text
  vtr::json::bounded<char, most> text;           // the last one that somebody put there
};
struct note {
  std::string_view text;
  static constexpr auto json = vtr::json::members();
};

inline web::html page() { return web::html{clipboard_page}; }
inline note look(const clipboard& here) { return {here.text.view()}; }
inline web::status put(clipboard& here, const note& given) {
  if (!here.text.assign(given.text)) // too long
    return {413};
  return web::no_content();
}
struct clipboard_api
    : web::routes<web::get<"/", page>, web::get<"/text", look>, web::put<"/text", put>> {};

// Until somebody shuts the machine down, or wants it to start again.
vtr::task<hv::power_wish> share_clipboard(auto& net, hv::guest& vm) {
  clipboard here;
  const auto ended = co_await vtr::exec::when_any(
      [&](auto stop) { return hv::shutdown_requested(vm, stop); },
      [&](auto stop) {
        return web::serve<clipboard_api>(net, here, web::port{80}, web::from_everywhere{},
                                         web::found_as{"clip"}, stop);
      });
  co_return *std::get<0>(ended.value); // the server ends only when it is told to
}
