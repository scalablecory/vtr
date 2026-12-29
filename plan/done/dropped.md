# Items dropped from the plan

An open item leaves the plan by being done, or by a line here with its reason: it was done
already, it was in the plan twice, or something overtook it. The owner's wishes are never
dropped. `tools/plan.py census` reads the lines. Each is a list item that names the phase
(or `tools`, `upkeep`) with a colon, then the item's first words in double quotes with a
colon, then the reason and where its twin is.

None yet.
