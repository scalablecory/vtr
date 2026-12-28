"""Supported native-only source profiles shared by component and outer lint."""
import glob
import os

# Source prefixes compiled only by another preset, and that preset (for clang-tidy).
TIDY_CROSS = {'hal/aarch64/src/': 'qemu-aarch64', 'hal/cortex_m/src/': 'qemu-cortex-m',
              'hal/riscv/src/': 'qemu-riscv32',
              'hal/wasm/src/': 'wasm', 'hal/wasm/examples/moon.cpp': 'wasm',
              'hal/wasm/tests/wasm_probe.cpp': 'wasm', 'hal/wasm/tests/wasm_throws.cpp': 'wasm',
              'hal/x86_64/src/': 'kvm-x86_64',
              # the rest of hyperv is also built on an x86-64 host
              'hal/hyperv/src/timer.cpp': 'kvm-x86_64',
              'hal/hyperv/src/machine.cpp': 'kvm-x86_64',
              # a hosted program has the C library's own functions
              'libraries/core/c-functions/src/': 'kvm-x86_64',
              'hal/rp2350/tests/target_probe.cpp': 'qemu-cortex-m',
              # the Arm EHABI's ABI layers are built only for no-OS Arm
              'libraries/core/unwind/src/ehabi_abi.cpp': 'qemu-cortex-m',
              'libraries/core/unwind/src/abi.cpp': 'kvm-x86_64',
              'libraries/core/unwind/src/image_tables.cpp': 'kvm-x86_64',
              'libraries/core/cxxabi/src/end_cleanup.cpp': 'qemu-cortex-m',
              # an image's programs in a guide of the desktop's
              'hal/linux/desk-board/examples/plant_pot_image.cpp': 'kvm-x86_64',
              'hal/linux/desk-board/examples/plant_pot_hyperv.cpp': 'kvm-x86_64',
              'hal/raspberry-pi/examples/parcel_counter_pi.cpp': 'qemu-aarch64-kernel',
              'hal/raspberry-pi/examples/scale_display_pi.cpp': 'qemu-aarch64-kernel',
              # an image's part of a library with a hosted one
              'libraries/core/throw-trace/src/image.cpp': 'kvm-x86_64',
              # the C++ runtime's ABI layer is built only without a hosted runtime
              'libraries/core/cxxabi/src/': 'kvm-x86_64'}
# The same for a preset whose headers not every machine has (decision 0210): without them
# lint says so and leaves these sources unchecked.
TIDY_MACHINE = {'hal/windows/': 'windows-clang',
                # these read the Microsoft C++ ABI
                'libraries/core/throw-trace/src/causes_microsoft.cpp': 'windows-clang',
                'libraries/core/throw-trace/tests/throw_trace_causes_microsoft_test.cpp':
                    'windows-clang',
                # these call Winsock beside the library
                'libraries/net/web-client/tests/web_client_plain_sockets_windows.cpp':
                    'windows-clang',
                'libraries/net/web-client/tests/web_client_small_web_windows.cpp':
                    'windows-clang'}
# What such a preset needs, as its toolchain file looks for it.
MACHINE_HEADERS = {'windows-clang': (
    'VTR_WINDOWS_VC_ROOT', '/mnt/?/Program Files*/Microsoft Visual Studio/*/*/VC/Tools/MSVC/*')}


def absent_here(preset):
    """Whether `preset` needs headers this machine does not have."""
    if preset not in MACHINE_HEADERS:
        return False
    variable, pattern = MACHINE_HEADERS[preset]
    return not os.environ.get(variable) and not glob.glob(pattern)
