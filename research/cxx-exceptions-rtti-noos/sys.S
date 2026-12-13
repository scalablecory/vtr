/* _start and probe_exit for the runtime probe (research/cxx-exceptions-rtti-noos.md).
   The probes run as static Linux processes (natively or under qemu-user) only to prove
   the linked runtime works; nothing else of Linux is used: no libc, no loader. */
#if defined(__x86_64__)
  .text
  .globl _start
_start:
  andq $-16, %rsp
  /* The distribution's libsupc++ and libgcc_eh are built with -fstack-protector-strong
     and read the canary at %fs:0x28 (glibc's TCB). Give FS a base: arch_prctl
     (ARCH_SET_FS, tcb). libsupc++ also keeps its per-thread exception state
     (__cxa_get_globals) in TLS: local-exec, below the thread pointer, which must point at
     itself. A UEFI image would need the same before the first throw, per core. */
  leaq probe_tcb(%rip), %rax
  movq %rax, probe_tcb(%rip)
  movl $158, %eax
  movl $0x1002, %edi
  leaq probe_tcb(%rip), %rsi
  syscall
  call probe_start
  .globl probe_exit
probe_exit:
  movl $60, %eax
  syscall
  .bss
  .balign 64
probe_tls:
  .zero 4096
  .size probe_tls, 4096
probe_tcb:
  .zero 64
  .size probe_tcb, 64
#elif defined(__aarch64__)
  .text
  .globl _start
_start:
  /* libsupc++'s exception state is local-exec TLS: TPIDR_EL0 plus a 16-byte TCB. */
  adrp x0, probe_tls
  add x0, x0, :lo12:probe_tls
  msr tpidr_el0, x0
  bl probe_start
  .globl probe_exit
probe_exit:
  mov x8, #93
  svc #0
  .bss
  .balign 64
probe_tls:
  .zero 4096
  .size probe_tls, 4096
#elif defined(__arm__)
  .syntax unified
  .thumb
  .text
  .globl _start
  .thumb_func
_start:
  bl probe_start
  .globl probe_exit
  .thumb_func
probe_exit:
  movs r7, #1
  svc #0
#elif defined(__riscv)
  .text
  .globl _start
_start:
  .option push
  .option norelax
  la gp, __global_pointer$
  .option pop
  andi sp, sp, -16
  call probe_start
  .globl probe_exit
probe_exit:
  li a7, 93
  ecall
#endif
