# Items dropped from the plan

An open item leaves the plan by being done, or by a line here with its reason: it was done
already, it was in the plan twice, or something overtook it. The owner's wishes are never
dropped. `tools/plan.py census` reads the lines; each names the phase (or `tools`,
`upkeep`) and the item's first words:

```
- 12h: "first words of the item": the reason, and where its twin is.
```

None yet.
