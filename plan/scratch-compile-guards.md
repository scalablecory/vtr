# Scratch: two compile-time guards (removed before the report)

Items: plan/phase-12d-application-libraries.md, WRP-4's "No test guards the order";
plan/phase-12g-showcase.md, `host_events`' silent skip of a one-argument setter.

1. web_heads_test: a case that a plain table's prepared heads start with 200 (checked at
   run time from a constexpr value, so the reorder mutant builds and fails); a mutation
   entry in libraries/net/web/tests/mutations.json moving the own codes first.
2. event_log.hpp: `else static_assert(!requires { sink.set_utc_offset(utc); }, ...)` and
   the approximate form. A compile-fail test (the `*_refused` pattern): case 0 compiles
   (a two-argument sink and one with no setter), cases 1 and 2 each fail with the message.
   No mutation entry for the static_assert lines (tests.md: a must-fail-to-compile guard
   reads INVALID).
3. footprint.py diff --symbols on hello_web kvm-x86_64 (+0 expected); tests on linux-gcc
   and linux-clang; ci.sh deps; tick both reworded; plan.py write.
