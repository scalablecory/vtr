# Changelog: passwords

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- New (decision 0282): `keeper`, which makes the lines that a server keeps for its users'
  passwords and checks them at a login, in slices of half a millisecond, one at a time, so
  that the loop goes on with its other work; `login_answer`, which is false for a wrong
  password, for a name that nobody has and for a check that was stopped, and does not
  compile in a race, nor become a `std::optional` by `=`.
- Known hazards (README): "The keeper does not slow down who guesses.", "A stranger can
  fill the line.", "After an await the user may have changed.", "A `std::optional` around
  an answer is true for a wrong password.", "The dynamic loader may keep 32 bytes.", "A
  stopped check is false.", "A long password is hashed in one go.", "A line with more
  memory than the keeper has is slower, and gives it back in one go." and "A damaged line
  is refused at once,".
