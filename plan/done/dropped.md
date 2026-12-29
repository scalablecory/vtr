# Items dropped from the plan

An open item leaves the plan by being done, or by a line here with its reason: it was done
already, it was in the plan twice, or something overtook it. The owner's wishes are never
dropped. `tools/plan.py census` reads the lines. Each is a list item that names the phase
(or `tools`, `upkeep`) with a colon, then the item's first words in double quotes with a
colon, then the reason and where its twin is.

## The notes of upkeep passes (2026-12-28)

Each pass of 2026-12-19 filed the same reminders again as open items. Their text stands in
[upkeep.md](upkeep.md), under each pass; what they remind of is held where the reason says.

- upkeep: "Carry the existing size exceptions and Code structure extractions": twice; `plan/upkeep.md`, "Code structure", has them, and the ratchets hold the backlogs
- upkeep: "Carry the existing 13h C7 note": done; C7 is ticked in phase 13h's record
- upkeep: "Leave proposed decisions 0053, 0054 and 0082": twice; 0053 and 0054 are superseded, and phase 13h's A4 has the proposed records
- upkeep: "Carry the earlier size extractions": twice, as the first line above
- upkeep: "Proposed decisions still need the owner's acceptance; deletion": twice; phase 13h's A4
- upkeep: "Carry the existing size extractions, release/comment backlogs": twice, as the first line above
- upkeep: "ResourceWarnings recur in check.py:1036": twice; `plan/upkeep.md`, "Upkeep passes", keeps the first one of them
- upkeep: "Proposed decisions remain for the owner": twice; phase 13h's A4
- upkeep: "Carry existing size extractions, release/comment backlogs": twice, as the first line above
- upkeep: "Carry recurring tool-file-lifetime ResourceWarnings": twice, as the other ResourceWarnings
- upkeep: "Proposed decisions still need the owner's acceptance; published": twice; phase 13h's A4
- upkeep: "Carry existing size extractions, source/release/comment backlogs": twice, as the first line above
- upkeep: "Carry the existing four-provider memchr extraction item": twice; `plan/upkeep.md`, "Navigability", has the item
- upkeep: "All three original intermittent HTTPS causal failures": done on 2026-12-21; phase 12g's record has the cause and the repair
- upkeep: "Carry recurring tool-file ResourceWarnings": twice, as the other ResourceWarnings
- upkeep: "Owner decisions remain proposed-record acceptance": twice; phase 13h's A4 and approvals

## What the plan had twice, or asked no work for (2026-12-28)

- 12k: "QPACK images with HTTP/3 (the prepared-header item above).": twice; the item above it, "QPACK images, with HTTP/3.", stays in phase 12k
- 13h: "The workflows run on GitHub (they need the owner's push).": twice; they run on every push now, and phase 13h's "The GitHub workflows (`ci.yml`, `scheduled.yml`) pass" has what is left
- 13h: "The GitHub workflows run: not pushed": twice, as the line above
- 13h: "QEMU 11 in CI: the GitHub workflows": twice, as the line above; the item that stays names the QEMU build and its cache
- 16: "A client for a database, a library of its own": twice; phase 12r's sections 3 and 9 write the client for PostgreSQL
- 12c: "Hazards recorded, no fix possible in the design": asks for no work; the text stands in phase 12c, ticked as closed without a change
