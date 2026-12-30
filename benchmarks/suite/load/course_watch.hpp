// Looks at a server and at the shop's databases at the end of each piece of a long run
// (course.hpp).
#pragma once

#include <optional>
#include <utility>

#include "course.hpp"
#include "server_process.hpp"

namespace load {

class course_watch {
public:
  // Either may be null: it is not seen. All outlive this. `tool` is the program that makes the
  // load.
  course_watch(const server_process* server, const server_process* databases,
               const server_process& tool) noexcept
      : server_(server), databases_(databases), tool_(&tool) {}

  // Before the first piece, and at the end of each. False: the server has ended.
  [[nodiscard]] bool begin() {
    if (server_ == nullptr)
      return true;
    seen_.server = true;
    seen_.databases = databases_ != nullptr;
    return look_into(seen_.first);
  }
  [[nodiscard]] bool look() {
    if (server_ == nullptr)
      return true;
    course_look now;
    if (!look_into(now))
      return false;
    seen_.looks.push_back(now);
    return true;
  }
  [[nodiscard]] const course& so_far() const noexcept { return seen_; }

private:
  // What a program used since the last time, which begins anew. Nothing: it has ended.
  static std::optional<server_work> since(const server_process& program, server_times& last) {
    auto now = program.until_now();
    if (!now)
      return std::nullopt;
    const server_work out = last.at_ns != 0 ? work_between(last, *now) : server_work{};
    last = *std::move(now);
    return out;
  }
  bool look_into(course_look& out) {
    const auto used = since(*server_, server_last_);
    const auto holds = server_->holds();
    if (!used || !holds)
      return false;
    out.processors = used->processors;
    out.in_line = used->in_line;
    const auto tools = since(*tool_, tool_last_);
    seen_.lines = tools && lines_are_told();
    if (tools)
      out.tool_in_line = tools->in_line;
    out.holds = *holds;
    out.threads = server_last_.threads.size();
    if (!seen_.databases)
      return true;
    const auto theirs = since(*databases_, databases_last_);
    const auto their_holds = databases_->holds();
    seen_.databases = theirs && their_holds;
    if (seen_.databases) {
      out.databases = theirs->processors;
      out.databases_memory = their_holds->memory;
    }
    return true;
  }

  const server_process* server_;
  const server_process* databases_;
  const server_process* tool_;
  server_times server_last_, databases_last_, tool_last_; // at_ns is 0 before the first look
  course seen_;
};

} // namespace load
