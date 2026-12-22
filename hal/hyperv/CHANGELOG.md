# Changelog: hyperv

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0

- First version (decision 0200): discovery and privileges, the hypercall page with
  `post_message` and `signal_event`, the reference TSC page as a clock, the SynIC, and
  synthetic timers as an executor's idle source, which also boots an image without the
  x2APIC or the TSC-deadline timer.
