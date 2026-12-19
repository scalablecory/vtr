# M5 host TCP metadata self-review

## 1. Header

2026-12-19. Task: the third diagnostic delivery within phase 12g's “Diagnose
intermittent host HTTPS handshake failures.” Branch: codex/m5-host-https-failures.
Source tip 14e25f84 merged as 4d02a9ea without conflicts or source fixes; lead evidence
97e1d396 was merged first for this review. Lead reported the inspected three-step
build in 22.8 s, diagnostics/M1/hello/mDNS passes in 0.5/20.5/8.7/9.6 s, compliance
2 s and merged deps 104 s. PLAN write/check passed and main was pushed.

This closes a diagnostic unit, not the original task. All three intermittent failures
remain causally unresolved. The lead explicitly retains actual CI capture/retention
as pending; local passes and forced fixtures cannot close that item. The original
worktree, baseline and scratch investigation record remain preserved.

## 2. Process

The useful starting point was the actual registered legacy TCP4 path, not another
server implementation. The new CI public error, connection_reset, still conflates
EOF, close_notify, ECONNRESET and EPIPE. Reading that conversion before proposing a
fix prevented an unsupported peer-reset diagnosis.

A bounded debugger probe established that accept tuples, raw receive/send results,
reporter callbacks and close ordering could be observed without another runtime
hook. It did not reproduce the original failure. I would keep that separation, but
settle the complete collector/fixture contract before the first dependency run:
IPv4 and IPv6 primary flows, early controls followed by noise, readiness, collector
failure, positive success and independently owned cleanup.

## 3. Inefficiency

The first probe's narrowed PATH omitted /usr/sbin/nft. Its early TLS observations
were usable, but its later scenario failure was a setup failure, not a product
failure or pass. The corrected, four-worker loaded attempt passed in 22.67 s; that
validated observation mechanics only. Debugger stops and strace perturb scheduling.
The first tcpdump text also decoded public HTTP first lines; the final collector
forces the verified SLL2 60/80-byte snapshots instead of claiming payload exclusion
from default text output.

Late fixture corrections cost repeated work. Credential-directory ownership and
raced-kill cleanup required affected diagnostic/collector closing reruns. The IPv6
fixture originally checked arguments/profile while emitting IPv4 sample controls;
correcting that after the first deps pass required another collector closing run and
deps. The first deps took 108 s; the final one took 109 s. These were justified by
changed fixture/spec inputs, but avoidable with an earlier complete case inventory.

## 4. Rework

Lead review found real fidelity gaps: stop could mask a primary failure or abandon
later children; a profile found only at shutdown proved no startup ordering; and a
last-16-KB tail could lose the earliest primary close behind unrelated traffic.
The corrected design uses bounded listening/profile readiness, attempts every cleanup,
and retains primary controls separately with explicit truncation/cap/drop provenance.

The mDNS draft accessed an exception tuple directly although connect could fail
before annotation. Moving connect inside the guarded ownership path and keeping an
unknown tuple preserved the original exception; actual get_cert/check_renamed fixtures
now prove that. A trivial “assertion reached” flag was replaced by actual m1.main and
m1.fail carrier checks. The fixture's real mkdtemp also needed explicit ownership.

The ignored-SIGINT child fixture initially shortened every communicate timeout,
including terminal reap, to 20 ms. That could flake under load. A one-shot injected
first-stop failure now leaves the real bounded terminal reap intact. Independent
cleanup tolerates the deliberately raced kill. No lead source correction was needed
after merge; these issues were corrected during review before integration.

## 5. The work product

Keeping this in Python harnesses avoided another public/runtime hook and left all
C++/header/CMake content unchanged. The restored GCC server binary matched its original
SHA256 exactly. Existing runtime diagnostic byte costs and the canonical ASan week
duration gap remain open; this unit makes no new footprint or performance claim.

The collector confirms actual SLL2 and separate family snapshots before diagnosed
connections. Curl writes tuples to stderr without changing response stdout; Python
records its tuple before TLS takes ownership. A collector failure does not replace the
functional error. Positive collection and successful TLS clients reject false reports;
forced IPv4/IPv6 primary controls survive unrelated noise through retained evidence.
All existing certificate, TLS1.3, H2, response, concurrency and cleanup assertions stay.

Final closing scope was 53 kills: host diagnostics 0-12, reasons 0-13, collector 0-13,
cold prerequisites 1-4, GitHub tidy 5-6, ordinary peers 3 and runner 20-24. There were
45 compiled mutants, eight compile-unchecked shell/CMake/workflow entries, no invalid
or failed compiles, and no baseline failures. Compile-unchecked does not mean an
unchecked oracle verdict. Historical thirteen-entry collector logs are superseded by
the final fourteen-entry IPv6 log. The documented composition-only branch selections
were hello 0/384 and M1 0/43; no affected library/runtime spec was omitted by that
shortcut. All fourteen existing reason mutations were closed despite no runtime fix.

## 6. Scripts and tools

I checked plan/tools.md before proposing additions. Its existing retained-log summary,
mutation selection-versus-results report and measured mutation-estimate requests already
cover the manual testcase/log/ledger reductions used here. The full selection estimate
was approximately 7.3 hours, dominated by unchanged composition entries; the existing
composition rule and explicit per-spec indices supplied the appropriate scope. Extend
those existing requests when implemented; a new summary or ledger command is redundant.

The established tcpdump tool and m1_lab invocation pattern were reused under accepted
decision 0008; its Governs line was extended. The existing cold-installer fixture was
extended rather than replaced. No AF_PACKET parser, new peer tool, gdb/strace CI
dependency or new decision record was necessary.

## 7. Instructions

The worker instruction says “inspect check.py test --plan in a separate tool invocation
before launching execution.” I missed that order for run_serve_uefi, automatically
invoked by the runner mutation baseline. The later inspection showed zero steps and
the exact web_app_uefi target, and the baseline/five kills were valid, but it was not
a preflight. The rule was clear; no exception or new rule is warranted.

The existing failure-reporting instruction to test successful operations and reject
false reports was also sufficient. The missing IPv6 forced-flow proof and late ownership
work were case-planning omissions, not absent instructions. Source checks, probe setup
failures and unmet causal objectives must retain their separate labels.

## 8. Recommendations

- Agent/process: enumerate both address families and actual retention/ownership paths
  before committing the first fixture set; finish that set before source-closeout deps.
- Process: inspect every selected script oracle's plan before the mutation job can
  invoke its automatic baseline, including old tool specs selected conservatively.
- Tools: support the existing log-summary and mutation-ledger requests; do not create
  duplicate commands or another global rule for this session's late inspection.
- Code: defer further instrumentation until actual CI primary-flow metadata identifies
  the next missing boundary. Decline retries, delayed clients, weaker assertions and
  cause claims based on passing probes or an ambiguous public error.

Review work: text only. No builds, tests, mutations, scans, code fixes or pushes were
performed for this review.

## Lead disposition (2026-12-19)

Extended the existing failure-reporting instruction with supported data forms and
actual retention proof, including IPv4/IPv6. Promoted the existing mutation-ledger
request with per-spec selection modes, compile coverage versus oracle verdicts, and
historical/final labels. Existing log-summary and measured-estimate requests remain;
no duplicate command was added or claimed implemented.

Declined another preflight rule: the current separate plan-inspection instruction
already covers selected script oracles and their automatic mutation baselines. The late
inspection remains an execution-order mistake, with no retroactive exemption. Finishing
the fixture case inventory before costly closeout checks is the application of existing
quality requirements, not an additional global gate.

The next investigation step is actual CI primary-flow evidence. No cause, retry,
assertion relaxation, budget waiver or task deferral was accepted; the original three
obligations, worktree and baseline remain open and preserved.
