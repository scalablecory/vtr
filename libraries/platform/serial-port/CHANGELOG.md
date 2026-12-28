# Changelog: serial-port

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `port`: whole lines from a UART, over the `receiver` concept (decision 0273), with a
  simulated UART and a contract for the drivers of real ones. Known hazards: "A loop that
  is busy loses characters", "A character that was damaged into a good one is not seen",
  "A cable that is plugged in while the device sends", "A plug that is loose for a
  moment", "A fault at the end of a line costs the next one too".
- [USAGE.md](USAGE.md), a guide, on examples that are tested.
