// The /init of tools/kernel_vm.py's initramfs, linked static (the initramfs has no libc).
//
// Loads the modules under /mods in name order, mounts the host's root (the 9p tag "host",
// read-only) under a tmpfs overlay, switches into it, and runs the command /spec names:
// the working directory, the environment words up to an empty word, then argv, each word
// NUL-terminated. The command's status goes to the second serial port (/dev/ttyS1) as
// "kernel_vm status N" (N is 128 + the signal for a killed command, 125 when init itself
// failed), and the machine powers off. kernel_vm.py reads that line back as its own exit
// status; the console (ttyS0) carries the command's output.
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

enum { init_failed = 125 };

static void complain(const char* what, const char* name) {
  fprintf(stderr, "kernel_vm init: %s %s: %s\n", what, name, strerror(errno));
}

static int mount_at(const char* source, const char* target, const char* type, unsigned long flags,
                    const char* options) {
  mkdir(target, 0755);
  if (mount(source, target, type, flags, options) == 0)
    return 0;
  complain("mount", target);
  return -1;
}

#ifndef MODULE_INIT_COMPRESSED_FILE
#define MODULE_INIT_COMPRESSED_FILE 4 // <linux/module.h>, Linux 5.17
#endif

static int ends_with(const char* name, const char* suffix) {
  size_t n = strlen(name), k = strlen(suffix);
  return n > k && strcmp(name + n - k, suffix) == 0;
}

// A module file: name.ko, or name.ko.<compression> for a kernel that decompresses modules
// itself (kernel_vm.py puts a compressed one here only then).
static int only_modules(const struct dirent* e) { return strstr(e->d_name, ".ko") != NULL; }

static int load_modules(void) {
  struct dirent** names;
  int n = scandir("/mods", &names, only_modules, alphasort);
  if (n < 0)
    return 0; // every module the run needs is built in
  int failed = 0;
  for (int i = 0; i < n; ++i) {
    char path[300];
    snprintf(path, sizeof path, "/mods/%s", names[i]->d_name);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    int flags = ends_with(names[i]->d_name, ".ko") ? 0 : MODULE_INIT_COMPRESSED_FILE;
    if (fd < 0 || (syscall(SYS_finit_module, fd, "", flags) < 0 && errno != EEXIST)) {
      complain("load", path);
      failed = 1;
    }
    if (fd >= 0)
      close(fd);
    free(names[i]);
  }
  free(names);
  return failed ? -1 : 0;
}

// The whole of /spec, with a NUL after it so that a missing terminator ends the last word.
static char* read_spec(size_t* size) {
  int fd = open("/spec", O_RDONLY | O_CLOEXEC);
  if (fd < 0)
    return NULL;
  size_t cap = 4096, used = 0;
  char* data = malloc(cap + 1);
  for (;;) {
    if (used == cap)
      data = realloc(data, (cap *= 2) + 1);
    ssize_t got = read(fd, data + used, cap - used);
    if (got <= 0)
      break;
    used += (size_t)got;
  }
  close(fd);
  data[used] = 0;
  *size = used;
  return data;
}

// Splits the spec into its words; returns the count, with words[count] = NULL.
static size_t split_words(char* data, size_t size, char** words, size_t max) {
  size_t n = 0;
  for (size_t at = 0; at < size && n < max; at += strlen(data + at) + 1)
    words[n++] = data + at;
  words[n] = NULL;
  return n;
}

static void bring_up_loopback(void) {
  int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  struct ifreq r;
  memset(&r, 0, sizeof r);
  strcpy(r.ifr_name, "lo");
  if (s < 0 || ioctl(s, SIOCGIFFLAGS, &r) < 0) {
    complain("query", "lo");
  } else {
    r.ifr_flags |= IFF_UP;
    if (ioctl(s, SIOCSIFFLAGS, &r) < 0)
      complain("bring up", "lo");
  }
  if (s >= 0)
    close(s);
}

static int switch_root(void) {
  if (mount_at("host", "/lower", "9p", MS_RDONLY,
               "trans=virtio,version=9p2000.L,msize=512000,cache=loose,access=any") < 0 ||
      mount_at("tmpfs", "/upper", "tmpfs", 0, "mode=0755") < 0)
    return -1;
  mkdir("/upper/u", 0755);
  mkdir("/upper/w", 0755);
  if (mount_at("overlay", "/root", "overlay", 0,
               "lowerdir=/lower,upperdir=/upper/u,workdir=/upper/w") < 0)
    return -1;
  if (chdir("/root") < 0 || mount("/root", "/", NULL, MS_MOVE, NULL) < 0 || chroot(".") < 0 ||
      chdir("/") < 0) {
    complain("switch root to", "/root");
    return -1;
  }
  mount_at("proc", "/proc", "proc", 0, NULL);
  mount_at("sysfs", "/sys", "sysfs", 0, NULL);
  mount_at("devtmpfs", "/dev", "devtmpfs", 0, NULL);
  mount_at("devpts", "/dev/pts", "devpts", 0, "ptmxmode=0666");
  mount_at("tmpfs", "/dev/shm", "tmpfs", 0, "mode=1777");
  mount_at("cgroup2", "/sys/fs/cgroup", "cgroup2", 0, NULL);
  // A user's tests open TUN devices and write scratch files under /var/tmp.
  chmod("/dev/net/tun", 0666);
  chmod("/var/tmp", 01777);
  bring_up_loopback();
  return 0;
}

static int run(char** words, size_t count) {
  // words: the working directory, the environment up to "", then argv.
  size_t at = 1;
  clearenv();
  for (; at < count && words[at][0]; ++at)
    putenv(words[at]);
  ++at;
  if (at >= count) {
    fprintf(stderr, "kernel_vm init: /spec names no command\n");
    return init_failed;
  }
  pid_t child = fork();
  if (child < 0) {
    complain("fork", words[at]);
    return init_failed;
  }
  if (child == 0) {
    int null = open("/dev/null", O_RDONLY);
    if (null >= 0)
      dup2(null, 0);
    if (chdir(words[0]) < 0) {
      complain("chdir", words[0]);
      _exit(init_failed);
    }
    execvp(words[at], words + at);
    complain("exec", words[at]);
    _exit(127);
  }
  int status;
  while (waitpid(child, &status, 0) < 0)
    if (errno != EINTR)
      return init_failed;
  return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

// Mirrored in tools/kernel_vm.py (STATUS, INIT_FAILED): change both.
static void report(int status) {
  int fd = open("/dev/ttyS1", O_WRONLY | O_NOCTTY | O_CLOEXEC);
  if (fd < 0) {
    complain("open", "/dev/ttyS1");
    return;
  }
  char line[40];
  int n = snprintf(line, sizeof line, "kernel_vm status %d\n", status);
  if (write(fd, line, (size_t)n) != n)
    complain("write", "/dev/ttyS1");
  tcdrain(fd);
  close(fd);
}

int main(void) {
  mount_at("proc", "/proc", "proc", 0, NULL);
  mount_at("devtmpfs", "/dev", "devtmpfs", 0, NULL);
  int status = init_failed;
  size_t size = 0;
  char* spec = read_spec(&size);
  static char* words[4096];
  size_t count = spec ? split_words(spec, size, words, 4095) : 0;
  if (!spec)
    complain("read", "/spec");
  else if (load_modules() == 0 && switch_root() == 0)
    status = run(words, count);
  fflush(stdout);
  fflush(stderr);
  report(status);
  sync();
  reboot(RB_POWER_OFF);
  return 0;
}
