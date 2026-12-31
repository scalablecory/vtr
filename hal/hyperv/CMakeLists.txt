cmake_minimum_required(VERSION 3.28)
project(vtr-hyperv VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# The Hyper-V guest (decision 0200): the hypervisor's own interface, and VMBus (decision
# 0201), whose objects an image links only if it names them. x86-64 only.
set(hyperv_deps core allocators buffer time coro executor async-io x86_64)
set(hyperv_vmbus src/vmbus.cpp src/vmbus_channel.cpp src/vmbus_message.cpp src/vmbus_poll.cpp
  src/vmbus_ring.cpp src/vmbus_further.cpp src/netvsc.cpp src/netvsc_data.cpp
  src/netvsc_message.cpp src/netvsc_further.cpp src/netvsc_lanes.cpp src/netvsc_spread.cpp
  src/storvsc.cpp src/storvsc_data.cpp src/storvsc_message.cpp src/time_sync.cpp
  src/guest.cpp src/guest_clock.cpp src/guest_storage.cpp src/kept_adapter.cpp src/kept_lanes.cpp
  src/shutdown.cpp)
if(VTR_FREESTANDING AND CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64")
  vtr_library(NAME hyperv KIND machine DEPS ${hyperv_deps}
    SOURCES src/synic.cpp src/timer.cpp src/machine.cpp ${hyperv_vmbus})
  # Booted tests need a composition root: platforms/x86_64-uefi has them (hyperv_*_qemu, and
  # guides_hyperv_*_qemu for the image code of examples/).
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
  # On an x86-64 host: everything but the idle wait, on a scripted hypervisor
  # (testing/hypervisor_model.hpp).
  vtr_library(NAME hyperv KIND machine DEPS ${hyperv_deps}
    SOURCES src/synic.cpp ${hyperv_vmbus})
  vtr_test(NAME hyperv_test SOURCES tests/hyperv_test.cpp DEPS hyperv)
  vtr_test(NAME hyperv_synic_test SOURCES tests/hyperv_synic_test.cpp DEPS hyperv)
  vtr_test(NAME hyperv_timer_test SOURCES tests/hyperv_timer_test.cpp DEPS hyperv)
  vtr_test(NAME hyperv_vmbus_message_test SOURCES tests/hyperv_vmbus_message_test.cpp DEPS hyperv)
  vtr_test(NAME hyperv_vmbus_ring_test SOURCES tests/hyperv_vmbus_ring_test.cpp DEPS hyperv)
  # The bus and its channels on the simulated host (testing/vmbus_host.hpp).
  vtr_test(NAME hyperv_vmbus_test SOURCES tests/hyperv_vmbus_test.cpp DEPS hyperv random)
  vtr_test(NAME hyperv_vmbus_growth_test SOURCES tests/hyperv_vmbus_growth_test.cpp DEPS hyperv)
  vtr_test(NAME hyperv_vmbus_loss_test SOURCES tests/hyperv_vmbus_loss_test.cpp DEPS hyperv)
  vtr_test(NAME hyperv_vmbus_host_test SOURCES tests/hyperv_vmbus_host_test.cpp DEPS hyperv)
  vtr_test(NAME hyperv_vmbus_channel_test SOURCES tests/hyperv_vmbus_channel_test.cpp DEPS hyperv)
  # With a thread for the host in one case: linux-tsan is its judge of races.
  vtr_test(NAME hyperv_vmbus_sleep_test SOURCES tests/hyperv_vmbus_sleep_test.cpp DEPS hyperv)
  # The network driver on the simulated switch port (testing/netvsp_model.hpp).
  vtr_test(NAME hyperv_netvsc_message_test SOURCES tests/hyperv_netvsc_message_test.cpp DEPS hyperv)
  vtr_test(NAME hyperv_netvsc_test SOURCES tests/hyperv_netvsc_test.cpp DEPS hyperv pools)
  vtr_test(NAME hyperv_netvsc_data_test SOURCES tests/hyperv_netvsc_data_test.cpp DEPS hyperv pools)
  vtr_test(NAME hyperv_netvsc_keepalive_test SOURCES tests/hyperv_netvsc_keepalive_test.cpp
           DEPS hyperv pools)
  # That switch port with several channels, and how it spreads frames: a guest by hand.
  vtr_test(NAME hyperv_switch_spread_test SOURCES tests/hyperv_switch_spread_test.cpp DEPS hyperv)
  vtr_test(NAME hyperv_netvsp_channels_test SOURCES tests/hyperv_netvsp_channels_test.cpp
           DEPS hyperv)
  # The network driver with several channels, on that switch port.
  vtr_test(NAME hyperv_netvsc_lanes_test SOURCES tests/hyperv_netvsc_lanes_test.cpp
           DEPS hyperv pools)
  vtr_test(NAME hyperv_netvsc_lanes_end_test SOURCES tests/hyperv_netvsc_lanes_end_test.cpp
           DEPS hyperv)
  # The same with a thread for each core. ThreadSanitizer (linux-tsan) is its judge of races.
  vtr_test(NAME hyperv_netvsc_lanes_threads_test
           SOURCES tests/hyperv_netvsc_lanes_threads_test.cpp DEPS hyperv)
  vtr_test(NAME hyperv_netvsc_lanes_random_test SOURCES tests/hyperv_netvsc_lanes_random_test.cpp
           DEPS hyperv)
  # The storage driver on the simulated storage controller (testing/storvsp_model.hpp).
  vtr_test(NAME hyperv_storvsc_message_test SOURCES tests/hyperv_storvsc_message_test.cpp
           DEPS hyperv)
  vtr_test(NAME hyperv_storvsc_test SOURCES tests/hyperv_storvsc_test.cpp DEPS hyperv)
  vtr_test(NAME hyperv_storvsc_data_test SOURCES tests/hyperv_storvsc_data_test.cpp DEPS hyperv)
  vtr_test(NAME hyperv_storvsc_loss_test SOURCES tests/hyperv_storvsc_loss_test.cpp DEPS hyperv)
  vtr_test(NAME hyperv_blank_disk_test SOURCES tests/hyperv_blank_disk_test.cpp DEPS hyperv)
  # The host's time, from the simulated service (testing/time_sync_model.hpp).
  vtr_test(NAME hyperv_time_sync_test SOURCES tests/hyperv_time_sync_test.cpp DEPS hyperv)
  # A program's machine (testing/machine.hpp), and the devices that need one.
  vtr_test(NAME hyperv_guest_test SOURCES tests/hyperv_guest_test.cpp DEPS hyperv)
  vtr_test(NAME hyperv_run_end_test SOURCES tests/hyperv_run_end_test.cpp DEPS hyperv)
  vtr_test(NAME hyperv_device_test SOURCES tests/hyperv_device_test.cpp DEPS hyperv)
  vtr_test(NAME hyperv_guest_memory_test SOURCES tests/hyperv_guest_memory_test.cpp
           DEPS hyperv allocators REFUSES_NTH)
  vtr_test(NAME hyperv_kept_adapter_test SOURCES tests/hyperv_kept_adapter_test.cpp DEPS hyperv)
  vtr_test(NAME hyperv_shutdown_test SOURCES tests/hyperv_shutdown_test.cpp DEPS hyperv)
  vtr_test(NAME hyperv_diary_test SOURCES tests/hyperv_diary_test.cpp DEPS hyperv)
  vtr_fuzz(NAME hyperv_time_sync_fuzz SOURCES fuzz/time_sync_fuzz.cpp DEPS hyperv
           CORPUS ${CMAKE_CURRENT_LIST_DIR}/fuzz/time_sync_corpus)
  vtr_fuzz(NAME hyperv_shutdown_fuzz SOURCES fuzz/shutdown_fuzz.cpp DEPS hyperv
           CORPUS ${CMAKE_CURRENT_LIST_DIR}/fuzz/shutdown_corpus)
  vtr_fuzz(NAME hyperv_host_fuzz SOURCES fuzz/host_fuzz.cpp DEPS hyperv
           CORPUS ${CMAKE_CURRENT_LIST_DIR}/fuzz/corpus)
  vtr_fuzz(NAME hyperv_vmbus_fuzz SOURCES fuzz/vmbus_fuzz.cpp DEPS hyperv
           CORPUS ${CMAKE_CURRENT_LIST_DIR}/fuzz/vmbus_corpus)
  vtr_fuzz(NAME hyperv_netvsc_fuzz SOURCES fuzz/netvsc_fuzz.cpp DEPS hyperv
           CORPUS ${CMAKE_CURRENT_LIST_DIR}/fuzz/netvsc_corpus)
  vtr_fuzz(NAME hyperv_lanes_fuzz SOURCES fuzz/lanes_fuzz.cpp DEPS hyperv
           CORPUS ${CMAKE_CURRENT_LIST_DIR}/fuzz/lanes_corpus)
  vtr_fuzz(NAME hyperv_storvsc_fuzz SOURCES fuzz/storvsc_fuzz.cpp DEPS hyperv
           CORPUS ${CMAKE_CURRENT_LIST_DIR}/fuzz/storvsc_corpus)
  vtr_benchmark(NAME hyperv_bench SOURCES benchmarks/hyperv_bench.cpp DEPS hyperv)
  vtr_benchmark(NAME hyperv_netvsc_bench SOURCES benchmarks/netvsc_bench.cpp DEPS hyperv pools)
  vtr_benchmark(NAME hyperv_storvsc_bench SOURCES benchmarks/storvsc_bench.cpp DEPS hyperv)
  # The programs of USAGE.md, on the simulated host; the two with a BOARD are for an image.
  vtr_example(NAME hyperv_first DEPS hyperv OUTPUT examples/hyperv_first.out FOOTPRINT hyperv
    SOURCES examples/hyperv_first.cpp examples/boot_diary.hpp examples/simulated_pc.hpp)
  vtr_example(NAME hyperv_faults DEPS hyperv OUTPUT examples/hyperv_faults.out
    SOURCES examples/hyperv_faults.cpp examples/boot_diary.hpp examples/simulated_pc.hpp)
  vtr_example(NAME hyperv_adapter DEPS hyperv OUTPUT examples/hyperv_adapter.out
    SOURCES examples/hyperv_adapter.cpp examples/adapter_life.hpp)
  vtr_example(NAME hyperv_machine DEPS hyperv BOARD x86_64
    SOURCES examples/hyperv_machine.cpp examples/boot_diary.hpp)
  vtr_example(NAME hyperv_life DEPS hyperv BOARD x86_64
    SOURCES examples/hyperv_life.cpp examples/adapter_life.hpp)
endif()
