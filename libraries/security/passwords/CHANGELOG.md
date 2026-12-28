# Changelog: passwords

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- New (decision 0282): `keeper`, which makes the lines that a server keeps for its users'
  passwords and checks them at a login, in slices of half a millisecond, one at a time, so
  that the loop goes on with its other work; `login_answer`, which is false for a wrong
  password, for a name that nobody has and for a check that was stopped.
