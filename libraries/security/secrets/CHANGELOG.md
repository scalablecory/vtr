# Changelog: secrets

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- New (decision 0279): `read_or_make` and `read_or_make_key` read a secret from its file,
  or make and keep it, in one call, and say when it is new; `path_for`, the place where a
  user's programs keep their files; `read_key`, `read`, `make`, `replace` and `lock`;
  `ask_passphrase` and `ask_new_passphrase`; `bytes`, which is erased when it goes. The
  steps are templates over `file_calls` and `console_calls`, which a system gives.
- `with_group`: the group of the file's folder is meant to have the secret too, as in a
  container's volume. What `read` finds says in `because` why others can use it.
- A usage guide (`USAGE.md`) with three programs. The first needs `path_for`,
  `read_or_make_key` and `read_key` alone.
- Known hazards (README): "A path without a folder is another secret in each folder.",
  "Only the file's own folder is looked at.", "In a folder like /tmp a stranger can come
  first.", "A restored backup may stop the program.", "A program that is killed while it
  asks leaves a terminal that shows nothing.", "A pasted line that comes late is not
  seen.", "Nobody may learn that a secret is new.", "Swap and crash files are not
  covered." and "An ended program can leave a second
  file with the secret."
