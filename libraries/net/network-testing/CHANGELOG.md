# Changelog: network-testing

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `made_up_network` (decision 0261): a network that a test makes up, for a program over
  `net::network`, with names, a clock, a date and an authority of its own.
- `net::testing::server`, which plays a list of steps, and `web::testing::server`, which
  answers by path over http and https and has bad days.
- `expect_failure`: runs a program that has to fail, and says how it did.
- `made_up_network::ctrl_c` and `tell`, as a system's network has them, and for the test
  `press_ctrl_c` and `told`.
- `made_up_network::read_secret`, `write_secret` and `write_new_secret`, as a system's
  network has them, and `files`, with which a test reads and changes what they keep.
- Hazard named: "A program that is stuck ends the whole test program".
