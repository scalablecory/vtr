/* LD_PRELOAD shim for running avahi-daemon (and its private D-Bus) in an unprivileged
 * user namespace, where only our own uid is mapped. avahi-daemon chowns its runtime
 * directory to the "avahi" user and then insists on that owner; here the "avahi" user and
 * group resolve to root and ownership changes succeed without doing anything. Test tooling
 * only. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <grp.h>
#include <pwd.h>
#include <string.h>
#include <sys/types.h>

int chown(const char *p, uid_t u, gid_t g) { (void)p; (void)u; (void)g; return 0; }
int fchown(int fd, uid_t u, gid_t g) { (void)fd; (void)u; (void)g; return 0; }
int lchown(const char *p, uid_t u, gid_t g) { (void)p; (void)u; (void)g; return 0; }
int setgroups(size_t n, const gid_t *g) { (void)n; (void)g; return 0; }

struct passwd *getpwnam(const char *name) {
  struct passwd *(*real)(const char *) = (struct passwd * (*)(const char *)) dlsym(RTLD_NEXT, "getpwnam");
  return real(strcmp(name, "avahi") == 0 ? "root" : name);
}

struct group *getgrnam(const char *name) {
  struct group *(*real)(const char *) = (struct group * (*)(const char *)) dlsym(RTLD_NEXT, "getgrnam");
  return real(strcmp(name, "avahi") == 0 ? "root" : name);
}
