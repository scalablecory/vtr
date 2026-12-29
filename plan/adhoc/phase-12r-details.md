# Phase 12r: the detail of its long items

From [the plan](../phase-12r-benchmark-suite.md).

## Which key files a server takes

One rule for a server's certificate (`web::from_files`) and for the secrets of decisions
0279 and 0282. Refused now, though ordinary:

- root's key with 0640 and the server's group;
- a container's secrets, which are root's with 0440 or 0444;
- systemd's `LoadCredential`.

Proposal (the PC lead, 2026-12-29): a file that belongs to root and that only root can
change is served when our group can read it, with a line that says who else can. One that
everybody can read stays refused, except in a folder that systemd or the container names
for it, if that can be known surely.

It needs a fresh reader when it is code. Until then the refusal says what helps for whose
file (`mend_of` in `hal/linux/net-linux/src/secret_file.cpp`).
