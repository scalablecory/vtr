#!/bin/sh
# Heap the GNU runtime takes in the eh probe (research/cxx-exceptions-rtti-noos.md): bytes
# malloc'd by static initialisation (libsupc++'s emergency pool), then the total after one
# throw and catch. Run after run_link.py; needs gdb and gdb-multiarch.
D=${D:-$(dirname "$0")/../../build/eh-probe/link}
cd "$D" || exit 1
show() { grep '^\$' | tr '\n' ' '; echo; }
printf 'x86_64     '
gdb -q -batch -ex 'break probe_exit' -ex run -ex 'print (unsigned long)probe_init_bytes' \
  -ex 'print (unsigned long)probe_malloc_bytes' ./x86_64-eh.elf 2>&1 | show
remote() {  # target port emulator...
  t=$1; p=$2; shift 2
  "$@" -g "$p" "./$t-eh.elf" 2>/dev/null &
  sleep 1
  printf '%-10s ' "$t"
  gdb-multiarch -q -batch -ex "target remote :$p" -ex 'break probe_exit' -ex continue \
    -ex 'print (unsigned long)probe_init_bytes' -ex 'print (unsigned long)probe_malloc_bytes' \
    -ex kill "./$t-eh.elf" 2>&1 | show
  wait
}
remote aarch64 12345 qemu-aarch64
remote cortex-m33 12346 qemu-arm
remote rv32 12347 qemu-riscv32 -cpu \
  rv32,zba=true,zbb=true,zbs=true,zbkb=true,zcb=true,zcmp=true,f=false,d=false,zfa=false
