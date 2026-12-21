# Selected source release waits

Baseline ab360818. Implement phase11b optional source-bound read, preserving general
leases, local cancellation and borrowed WRITE. Decision0119 leaves source policy open.

1. Inventory source APIs, callers and operation transitions; ask lead to select the
   smallest complete source policy before changing public APIs.
2. Independently baseline successful completed-read drop/release/reuse.
3. Implement one coherent selected source unit, with queued notifications, explicit
   allocator recovery and owner-core lifetime. No universal notifier or default change.
4. First builds: named GCC/Clang targets, source/size preflight and selected/unselected
   cost witnesses; then lifecycle ASan, mutations and component gates. One job,
   six build/four tidy workers, nice5. Lead owns generated plan/status and outer gates.

Source-policy decision and exact scope are pending. No status advance is claimed.
