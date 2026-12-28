# Changelog: secrets

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- New (decision 0279): `read_or_make` and `read_or_make_key` read a secret from its file,
  or make and keep it, in one call; `read_key`, `read`, `make`, `replace` and `lock`;
  `ask_passphrase` and `ask_new_passphrase`; `bytes`, which is erased when it goes. The
  steps are templates over `file_calls` and `console_calls`, which a system gives.
- A usage guide (`USAGE.md`) with two programs.
- Known hazards (README): "Whoever may write in the folder can put an old file back,", "A
  restored backup may stop the program.", "A program that is killed while it asks leaves a
  terminal that shows nothing.", "Swap is not covered." and "An unfinished file may stay."
