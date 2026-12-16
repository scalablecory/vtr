# 0113: Pools take pages on demand

- Status: proposed
- Date: 2026-12-16
- Phase: 12g
- Governs: `libraries/core/allocators/`

Work in progress (the worker's plan, replaced by the record):
1. Read the direction (plan/rules.md), decisions 0014, 0040, 0096 item 4, the allocators
   README, provider.hpp, pages.hpp.
2. Survey the static pools in hello_web (nm), the platforms' memory providers and
   setup_memory, tcp_memory, the web hosts' pools, buffer_pool, block_arenas.
3. Write the record: interface, system heap growth, pools, hosts, pay-for-use, migration,
   what stays static; the 12g sub-items.
4. decisions.py check, docs_check.py, plan.py write/check.
