// How the shop says no: {"error":"<word>"}, whoever refuses, a call, its filter, the router or the
// server.
#pragma once

#include <cstdint>
#include <exception>
#include <string_view>
#include <vtr/http/server.hpp>
#include <vtr/json/members.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/refusals.hpp>

namespace shop {

using namespace vtr;

struct trouble {
  std::string_view error;
  static constexpr auto json = json::members();
};

struct answers {
  static web::with_status<trouble> answer_refusal(const web::refused& why) noexcept {
    if (!why.word.empty()) // which a call or its filter has chosen
      return {why.status, {why.word}};
    switch (why.status) {
    case 404:
      return {404, {"not_found"}};
    case 413:
      return {413, {"too_large"}};
    case 422: // JSON that is right, with a number in it that is not
      return {400, {"bad_request"}};
    default:
      return {why.status, {why.status < 500 ? "bad_request" : "busy"}};
    }
  }

  // Whatever a call throws is a server that is away or has no room: the client may come again.
  // What it was is not for the client.
  static void answer_failure(const http::request_head&, const std::exception*,
                             http::response& rs) noexcept {
    rs.status = 503;
  }
};

} // namespace shop
