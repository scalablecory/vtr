// The C library the toolchains' C++ runtime (libsupc++, libgcc_eh or libgcc's unwinder)
// asks for, at its smallest, for research/cxx-exceptions-rtti-noos.md. The set of symbols
// here is itself a result: it is what a no-OS image must provide to link the GNU runtime.
// Freestanding C; no headers but <stddef.h>.
#include <stddef.h>

void probe_exit(int) __attribute__((noreturn));

void* memcpy(void* d, const void* s, size_t n) {
  unsigned char* o = d;
  const unsigned char* i = s;
  while (n--) *o++ = *i++;
  return d;
}
void* memmove(void* d, const void* s, size_t n) {
  unsigned char* o = d;
  const unsigned char* i = s;
  if (o < i) {
    while (n--) *o++ = *i++;
  } else {
    while (n--) o[n] = i[n];
  }
  return d;
}
void* memset(void* d, int c, size_t n) {
  unsigned char* o = d;
  while (n--) *o++ = (unsigned char)c;
  return d;
}
int memcmp(const void* a, const void* b, size_t n) {
  const unsigned char* x = a;
  const unsigned char* y = b;
  for (; n; --n, ++x, ++y)
    if (*x != *y) return *x - *y;
  return 0;
}
size_t strlen(const char* s) {
  size_t n = 0;
  while (s[n]) ++n;
  return n;
}
int strcmp(const char* a, const char* b) {
  while (*a && *a == *b) ++a, ++b;
  return (unsigned char)*a - (unsigned char)*b;
}
char* strchr(const char* s, int c) {
  for (;; ++s) {
    if (*s == (char)c) return (char*)s;
    if (!*s) return 0;
  }
}
void abort(void) { probe_exit(99); }
void __stack_chk_fail(void) { probe_exit(98); }
char* getenv(const char* n) { (void)n; return 0; }
char* secure_getenv(const char* n) { (void)n; return 0; }
unsigned long strtoul(const char* s, char** e, int b) { (void)b; if (e) *e = (char*)s; return 0; }
unsigned long __isoc23_strtoul(const char* s, char** e, int b) { return strtoul(s, e, b); }

// A bump arena: libsupc++ allocates its emergency pool at static initialisation and
// each thrown object with malloc. Counting the bytes shows what a fixed pool must hold.
static unsigned char arena[96 * 1024] __attribute__((aligned(16)));
static size_t arena_used;
size_t probe_malloc_bytes;
void* malloc(size_t n) {
#if defined(PROBE_NO_HEAP)
  (void)n;
  return 0;
#endif
  n = (n + 15) & ~(size_t)15;
  if (arena_used + n > sizeof arena) return 0;
  void* p = arena + arena_used;
  arena_used += n;
  probe_malloc_bytes += n;
  return p;
}
void free(void* p) { (void)p; }

// glibc's locking entry points, which the Linux-built runtime calls unconditionally. One
// core and no threads: they do nothing.
int pthread_mutex_lock(void* m) { (void)m; return 0; }
int pthread_mutex_unlock(void* m) { (void)m; return 0; }
int pthread_cond_wait(void* c, void* m) { (void)c; (void)m; return 0; }
int pthread_cond_broadcast(void* c) { (void)c; return 0; }
int pthread_once(int* once, void (*init)(void)) {
  if (!*once) {
    *once = 1;
    init();
  }
  return 0;
}

// libsupc++'s default terminate handler prints the exception's demangled type to stderr:
// it pulls in the demangler (cp-demangle.o) and stdio. An image replaces it; defining
// it here keeps vterminate.o out of the link.
void probe_verbose_terminate(void) __asm__("_ZN9__gnu_cxx27__verbose_terminate_handlerEv");
void probe_verbose_terminate(void) { probe_exit(97); }

#if defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__))
// libgcc_eh built for glibc 2.35 or later finds a PC's unwind tables with
// _dl_find_object, which returns the address of the image's PT_GNU_EH_FRAME
// (.eh_frame_hdr). One image, so one answer: walk our own program headers.
typedef struct {
  unsigned char ident[16];
  unsigned short type, machine;
  unsigned int version;
  unsigned long entry, phoff, shoff;
  unsigned int flags;
  unsigned short ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
} ehdr64;
typedef struct {
  unsigned int type, flags;
  unsigned long offset, vaddr, paddr, filesz, memsz, align;
} phdr64;
struct dl_find_object {
  unsigned long long dlfo_flags;
  void* dlfo_map_start;
  void* dlfo_map_end;
  void* dlfo_link_map;
  void* dlfo_eh_frame;
  unsigned long long reserved[7];
};
extern const ehdr64 __ehdr_start;
extern char __image_end_probe[] __asm__("_end");
int _dl_find_object(void* pc, struct dl_find_object* r) {
  (void)pc;
  const unsigned char* base = (const unsigned char*)&__ehdr_start;
  const phdr64* ph = (const phdr64*)(base + __ehdr_start.phoff);
  for (unsigned i = 0; i < __ehdr_start.phnum; ++i) {
    if (ph[i].type == 0x6474e550u) {  // PT_GNU_EH_FRAME
      // Non-PIE static image: vaddr is the address.
      r->dlfo_flags = 0;
      r->dlfo_map_start = (void*)base;
      r->dlfo_map_end = __image_end_probe;
      r->dlfo_link_map = 0;
      r->dlfo_eh_frame = (void*)ph[i].vaddr;
      return 0;
    }
  }
  return -1;
}
#endif

#if defined(__arm__)
// devkitARM's libsupc++ is configured with threads (for its console targets): the
// exception state lives behind a pthread key, created by a static initialiser.
static void* key_value;
int pthread_key_create(unsigned* k, void (*d)(void*)) { (void)d; *k = 0; return 0; }
int pthread_key_delete(unsigned k) { (void)k; return 0; }
void* pthread_getspecific(unsigned k) { (void)k; return key_value; }
int pthread_setspecific(unsigned k, const void* v) { (void)k; key_value = (void*)v; return 0; }
#endif

#if defined(__linux__) && defined(__aarch64__)
// The Debian/Ubuntu AArch64 cross runtime (GCC 13): built with outline atomics, whose
// start-up probe asks the kernel for HWCAP (0: no LSE, the LL/SC fallbacks), with the
// stack protector's global canary, and with eh_alloc.o calling a libstdc++ (not
// libsupc++) helper.
unsigned long __getauxval(unsigned long type) { (void)type; return 0; }
unsigned long __stack_chk_guard = 0x5a5a5a5a5a5a5a5aul;
void probe_throw_oor(const char*, ...) __asm__("_ZSt24__throw_out_of_range_fmtPKcz");
void probe_throw_oor(const char* f, ...) { (void)f; probe_exit(96); }
#endif

#if defined(PROBE_REGISTER_FRAMES)
// Bare-metal libgcc (RV32 here) has no program headers to search: crtbegin.o normally
// registers .eh_frame at start-up. The image links with -nostartfiles, so do it here.
// __eh_frame_start comes from the link (--defsym), the object is libgcc's private
// `struct object` (six words on ILP32; eight are reserved).
extern void __register_frame_info(const void*, void*);
extern const char __eh_frame_start[];
static void* frame_object[8];
void probe_register_frames(void) { __register_frame_info(__eh_frame_start, frame_object); }
#endif
