# Rules whose time has passed

Entries of `plan/rules.md`, "The owner's standing directions", word for word, moved here on
2026-12-28. "Above" and "below" in them mean that file as it was.

## Ended with M5, declared on 2026-12-28

- **M5 focus** (the owner, 2026-12-19): security-related diagnostics move to M6/12h for
  another agent (since 2026-12-28 they are phase 18's, in M9). Deliver M5 features and
  ordinary functional regression coverage; preserve existing assertions and report carried
  failures accurately. Exception (the owner, 2026-12-21): the intermittent host HTTPS
  handshake failures are M5 work again (phase 12g, "M5 validation").

- **The delegation under the owner's goal** "Execute the plan through M5" (set again
  2026-12-13): while it is active, the lead session decides what unblocks the plan, scope
  moves and deferrals included, and records each in a decision record or
  `plan/decisions-and-risks.md` as "decided by Claude under the delegation", with no
  questions to the owner. This is item 6's exception while the goal lasts; protocol
  deviations stay outside it. A worker does not decide these: it reports them to the
  lead.

## Replaced by the order of 2026-12-28, and the goal that ended with M5

- **Priority** (the owner, 2026-12-14): first the hello-web demo's completion (12d's
  "hello-web, the full demo" and every dependency it needs, pulled forward), then
  everything else that happens before hardware, then actual hardware. `PLAN.md`'s
  ordering section is rewritten to it once the owner approves the reorganization
  proposal (plan/reviews/2026-12-14-plan-reorganization.md).

- **The active execution goal** (the owner, 2026-12-18): execute M5 to completion using
  the defined orchestration process, with only one worker at a time. This replaces the
  two-worker allowance for this goal; the merge, checks and post-merge self-review
  loop still applies.

- **The milestones after M4** (the owner, 2026-12-17; `plan/milestones.md`; replaced from
  M6 on by the entry of 2026-12-28 above): M5 the hello-web showcase (closed by its
  dashboard page), M5b the application framework (phase 12i; the owner, 2026-12-23), M6
  its performance, M7 encrypted DNS in hello-web, M8 the Raspberry Pi drivers on QEMU and
  models, M9 Hyper-V and Windows, M10 to M17 one per hardware target, M18 the rest of the
  libraries, M19 the cloud images. A milestone takes items from any phase; work it needs
  moves ahead with it. The rules below for hardware and cloud bring-up still hold, with
  "M5" read as "the milestone before the bring-up".
