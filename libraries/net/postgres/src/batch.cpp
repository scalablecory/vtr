// The pool's part of a batch. It is one caller: it has one turn, one place in the line of those
// that wait, and one connection. A connection answers in the order of the statements, so the last
// answer is the only one that it waits for.
//
// Who ends a request that is on its way, `batched::sent`:
//
//   all are over                       take_all()
//   the time is up, or a token came    take_all(), which leaves the rest to the line
//   the caller is destroyed            sent_ones, the same
#include <utility>
#include <vtr/io/within.hpp>
#include <vtr/postgres/batch.hpp>
#include <vtr/postgres/detail/pool.hpp>

namespace vtr::postgres::detail {

namespace {

batched* first_left(batched* from) noexcept {
  while (from != nullptr && from->over)
    from = from->next;
  return from;
}
// Of the call that waits for a connection.
opening_failure why_of(const failure& thrown) noexcept {
  if (const auto own = static_cast<error>(thrown.detail()); thrown.is(own))
    return {.code = own};
  if (thrown.code() == errc::no_space) // for a frame, or for what net::connect needs
    return {.code = error::no_memory};
  return {error::nobody_answers, thrown.domain(), thrown.code(), thrown.detail(), 0};
}
question question_of(const batched& one) noexcept {
  return {.said = one.said, .wanted = one.wanted, .one_row = one.one_row};
}

// Of one that was sent, and whose answer nobody waits for any more.
error unanswered(const batched& one) noexcept {
  return only_reads(question_of(one)) ? error::timed_out : error::maybe_done;
}

// When run() is destroyed on its way: the line keeps what it has, and the answers, which others
// may still look at, say what is known.
class sent_ones {
public:
  explicit sent_ones(batched* first) noexcept : first_(first) {}
  sent_ones(const sent_ones&) = delete;
  sent_ones& operator=(const sent_ones&) = delete;
  ~sent_ones() {
    for (batched* each = first_left(first_); each != nullptr; each = first_left(each->next)) {
      if (each->sent == nullptr) {
        fail(*each, {.code = error::timed_out});
        continue;
      }
      const asked gone(*on, *std::exchange(each->sent, nullptr));
      fail(*each, {.code = unanswered(*each)});
    }
  }
  line* on = nullptr; // it is there as long as a request is on it

private:
  batched* first_;
};

} // namespace

// Those that are left, one behind the other, before anything of them goes out. Gives the last one
// that the line took, or null. One that it does not take has failed.
request* pool::put_all(line& on, batched* first) noexcept {
  request* last = nullptr;
  for (batched* each = first_left(first); each != nullptr; each = first_left(each->next)) {
    request* const made = request::make(*loop_);
    if (made == nullptr) {
      fail(*each, {.code = error::no_memory});
      continue;
    }
    made->said = each->said;
    made->values = each->values(*each);
    made->wanted = each->wanted;
    made->one_row = each->one_row;
    if (const auto wrong = on.add(*made, last != nullptr)) {
      made->free();
      fail(*each, {.code = *wrong});
      continue;
    }
    each->sent = last = made;
  }
  if (last != nullptr)
    on.bell.ring();
  return last;
}

// Why the server has no plan for `one`, although it was asked twice: an earlier one with the same
// text did not get one either, and heard the reason. Else `why`.
opening_failure without_plan(const batched* first, const batched& one, error why) noexcept {
  for (const batched* each = first; each != &one; each = each->next)
    if (each->failed && each->failed->code == error::wrong_statement &&
        each->said.hash == one.said.hash && each->said.text == one.said.text)
      return *each->failed;
  return {.code = why};
}

// Takes the answers. What is left then has to be sent once more; `forgotten`: the server had lost
// plans of this batch, which is an excuse once.
void pool::take_all(line& on, batched* first, alloc::arena& into, bool& forgotten) noexcept {
  bool again = false;
  for (batched* each = first_left(first); each != nullptr; each = first_left(each->next)) {
    const asked one(on, *std::exchange(each->sent, nullptr));
    const question what = question_of(*each);
    if (!one->over.is_set()) {
      fail(*each, {.code = unanswered(*each)});
    } else if (one->how == request::end::answered && !one->failure) {
      try {
        each->take(*each, *one.operator->(), into);
        each->over = true;
      } catch (const out_of_space&) { // the arena is full, and the statement has been done
        fail(*each, {.code = why_no_use(what, error::no_memory)});
      }
    } else if (const auto why = judge(*one.operator->(), what, !one->again || !forgotten)) {
      fail(*each, one->again ? without_plan(first, *each, *why) : opening_failure{.code = *why});
    } else {
      again = again || one->again;
    }
  }
  forgotten = forgotten || again;
}

task<bool> pool::ask_many(batched* first, alloc::arena& into, io::cancel_token stop,
                          has_to_be_awaited by) {
  by.is_awaited();
  const inside here(calls_);
  for (batched* each = first; each != nullptr; each = each->next) {
    if (each->said.wrong == nullptr)
      continue;
    tell(each->said.wrong);
    fail(*each, {.code = error::wrong_statement});
  }
  sent_ones sent(first);
  opening_failure why{.code = error::timed_out}; // of those that no connection has taken
  const time::instant end = loop_->now() + within_;
  const std::uint64_t turn = ++turns_; // also when a part is sent once more
  bool forgotten = false, stopped = false;
  while (first_left(first) != nullptr) {
    stopped = stop.requested();
    if (stopped || loop_->now() >= end)
      break;
    // As ask_now() does.
    line* on = singles_.empty() && expected_ == 0 ? choose() : nullptr;
    const bool waited = on == nullptr;
    if (waited)
      ++stats_.waited;
    try {
      while (on == nullptr && !stop.requested() && loop_->now() < end) {
        co_await wait(singles_, turn, end, stop);
        if (stop.requested() || loop_->now() >= end)
          settle(); // it may have been woken, too: that is the next one's now
        else
          on = choose();
      }
    } catch (const failure& thrown) {
      why = why_of(thrown);
    }
    if (on == nullptr) {
      stopped = stop.requested();
      break;
    }
    const bool last_expected = waited && expected_ == 0;
    sent.on = on;
    request* const last = put_all(*on, first);
    if (last_expected)
      settle(); // a transaction may have waited for that
    if (last == nullptr)
      break;
    (void)co_await io::within(*loop_, end - loop_->now(), stop,
                              [&](io::cancel_token token) { return last->over.wait(token); });
    const bool answered = last->over.is_set();
    take_all(*on, first, into, forgotten);
    if (!answered) {
      stopped = stop.requested();
      break;
    }
  }
  for (batched* each = first_left(first); each != nullptr; each = first_left(each->next))
    fail(*each, why);
  if (stopped)
    co_return false;
  for (const batched* each = first; each != nullptr; each = each->next)
    if (each->failed)
      each->failed->raise();
  co_return true;
}

} // namespace vtr::postgres::detail
