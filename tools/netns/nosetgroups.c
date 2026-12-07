/* LD_PRELOAD shim for running dnsmasq in an unprivileged user namespace.
 * The namespace's gid map is written with setgroups denied, so dnsmasq's privilege drop
 * (setgroups) fails with EPERM even when asked to stay root. Test tooling only. */
#include <grp.h>
int setgroups(size_t n, const gid_t *g) { (void)n; (void)g; return 0; }
