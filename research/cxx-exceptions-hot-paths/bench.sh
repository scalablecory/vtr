#!/bin/sh
# ns per operation on x86-64 for research/cxx-exceptions-hot-paths.md: driver.cpp built
# -DPROBE_BENCH as a hosted program, linked with the kvm-x86_64 objects measure.py left
# in $O (run `measure.py --target x86_64` first) and the host's libstdc++ runtime. One
# core, pinned. Check `uptime` first and record the load with the numbers.
set -e
H=$(cd "$(dirname "$0")" && pwd)
R=$(cd "$H/../.." && pwd)
O=${O:-$R/build/eh-hot}
CPU=${CPU:-3}
L=$R/libraries
INC="-I$H -I$L/net/http/include -I$L/net/http2/include -I$L/net/tcp/include -I$L/net/ip/include
 -I$L/core/core/include -I$L/core/time/include -I$L/io/async-io/include -I$L/core/buffer/include
 -I$L/core/coro/include -I$L/core/allocators/include -I$L/core/pools/include"
DEF="-DVTR_MAX_CORES=16 -DVTR_ALLOC_MAX_CPUS=16 -DNDEBUG -DPROBE_BENCH"
for v in rc eh; do
  if [ $v = rc ]; then
    F="-fno-exceptions -fno-rtti -DVARIANT_RC"
    U="rc-parser rc-hpack rc-tcp rc-callers rc-chain"
  else
    F="-fexceptions -fno-rtti -DVARIANT_EH"
    U="eh-http_head_eh eh-hpack_eh tab-hpack eh-tcp_parse_eh eh-callers eh-chain"
  fi
  # shellcheck disable=SC2086
  /usr/bin/clang++-20 --target=x86_64-linux-gnu -O2 -std=c++23 -mno-red-zone $F $DEF $INC \
    -c "$H/driver.cpp" -o "$O/bench-$v-driver.o"
  objs=""
  for u in $U; do objs="$objs $O/x86_64-$u.o"; done
  # shellcheck disable=SC2086
  /usr/bin/clang++-20 -Wl,--gc-sections -o "$O/bench-$v" "$O/bench-$v-driver.o" $objs
  echo "== $v"
  taskset -c "$CPU" "$O/bench-$v"
done
