// The innermost handler of web::serve's server (detail/server.hpp), directly around the router.
#pragma once

#include <exception>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/http/server.hpp>
#include <vtr/web/detail/serving.hpp>

namespace vtr::web::detail {

// The router as one connection's handler: it refuses what the server refuses, says when a
// request is answered, and tells of failures: `Tell` takes the head and what was thrown.
template <class Router, class Tell>
class watched_handler {
  using request_type = typename request_of<Tell>::type;

public:
  watched_handler(Router& router, request_type& of, Tell& tell) noexcept
      : router_(&router), of_(&of), tell_(&tell) {}

  static constexpr bool pulls_body = http::pulling_handler<Router>;
  using prepared_heads = http::heads_of_t<Router>;

  // Throws: what the router's handler throws.
  decltype(auto) operator()(const http::request& rq, http::response& rs) {
    using answer = decltype((*router_)(rq, rs));
    if (const refusal* const no = of_->admit(rq.head)) {
      rs.status = no->status;
      if (no->status == 503)
        (void)rs.add_field("Retry-After", "1");
      if constexpr (http::refusing_handler<Router>) {
        router_->refusal_response(&rq.head, no->text, rs);
      } else {
        rs.content_type = no->type;
        (void)rs.write(no->text);
      }
      return answer();
    }
    return (*router_)(rq, rs);
  }

  // An events route's request; a refused one goes through the call above.
  bool streams(const http::request_head& head) const noexcept
    requires(http::mixed_handler<Router>)
  {
    return router_->streams(head) && of_->refuses(head) == nullptr;
  }
  template <class Body, class Out>
  vtr::task<void> stream(const http::request_head& head, Body& body, Out& out)
    requires(http::mixed_handler<Router>)
  {
    (void)of_->admit(head);
    of_->streams();
    return router_->stream(head, body, out);
  }

  void on_failure(const http::request_head& head, const std::exception* thrown) noexcept {
    router_->on_failure(head, thrown);
    (*tell_)(head, thrown);
  }
  void failure_response(const http::request_head& head, const std::exception* thrown,
                        http::response& rs) noexcept
    requires requires(Router& r) { r.failure_response(head, thrown, rs); }
  {
    router_->failure_response(head, thrown, rs);
  }
  void refusal_response(const http::request_head* head, std::string_view why,
                        http::response& rs) noexcept
    requires(http::refusing_handler<Router>)
  {
    router_->refusal_response(head, why, rs);
  }
  [[nodiscard]] auto unix_time() const noexcept
    requires requires(const Router& r) { r.unix_time(); }
  {
    return router_->unix_time();
  }
  // When a connection that nobody asks anything gives its buffers back (http::resting_handler).
  [[nodiscard]] time::duration quiet_after() const noexcept { return of_->all->quiet; }
  // http's call when an answer is written whole, or given up.
  void response_written() noexcept { of_->answered(); }

private:
  Router* router_;
  request_type* of_;
  Tell* tell_;
};

} // namespace vtr::web::detail
