# research

Records of what was learned from existing projects, standards and hardware, and how each
finding traces to a requirement, a decision and a test.

```text
source or issue -> verified observation -> failure pattern or unmet need
  -> requirement and alternatives -> decision -> implementation and test -> measured outcome
```

Planned organization:

- `projects/`: per-project studies (Seastar, Tokio, smoltcp, liburing, and others).
- `protocols/`: standards register with RFCs, errata and extension status.
- `hardware/`: board, device and hypervisor notes, verified against primary documentation.
- `community/`: user needs and recurring requests.
- `benchmarks/`: published results and methodology from other systems.
- `failure-patterns/`: recurring classes of defect and the tests that guard against them.

A record states the project version or commit, the source location, the date observed and
whether the claim was reproduced. Nothing is relied on until it is checked against its primary
source. Other projects are references and test peers; their code is not copied, and their
licenses are respected.

The record format is defined in Phase 0.
