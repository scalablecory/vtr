cmake_minimum_required(VERSION 3.28)
project(vtr-rp2350 VERSION 0.1.1 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# RP2350 peripheral drivers over regs buses (GPSDO HAT plan item F2): portable register
# logic, tested on any host against register models written from the datasheet. QEMU has
# no RP2350, so nothing here boots yet; the composition root is platforms/rp2350-gpsdo-hat
# (item F3).
vtr_library(NAME rp2350 KIND driver HEADER_ONLY
  DEPS core regs serial-bus arm designware time gpio pwm adc async-io i2s buffer barrier usb-device)
vtr_test(NAME rp2350_adc_test SOURCES tests/rp2350_adc_test.cpp DEPS rp2350 regs coro adc pools)
vtr_test(NAME rp2350_usb_device_test SOURCES tests/rp2350_usb_device_test.cpp
  DEPS rp2350 regs usb-device)
vtr_test(NAME rp2350_usb_host_test SOURCES tests/rp2350_usb_host_test.cpp
  DEPS rp2350 regs usb-device usb executor pools simulation)
vtr_test(NAME rp2350_clocks_test SOURCES tests/clocks_test.cpp DEPS rp2350 regs)
vtr_test(NAME rp2350_timer_gpio_test SOURCES tests/timer_gpio_test.cpp DEPS rp2350 regs)
vtr_test(NAME rp2350_tasks_test SOURCES tests/rp2350_tasks_test.cpp
  DEPS rp2350 regs coro executor pools i2c spi serial-bus)
vtr_test(NAME rp2350_pio_test SOURCES tests/pio_test.cpp DEPS rp2350 regs)
vtr_test(NAME rp2350_spi_test SOURCES tests/spi_test.cpp DEPS rp2350 regs)
vtr_test(NAME rp2350_i2c_test SOURCES tests/i2c_test.cpp DEPS rp2350 regs)
vtr_test(NAME rp2350_uart_test SOURCES tests/uart_test.cpp DEPS rp2350 regs arm)
vtr_test(NAME rp2350_dma_test SOURCES tests/dma_test.cpp DEPS rp2350 regs)
vtr_test(NAME rp2350_pwm_test SOURCES tests/rp2350_pwm_test.cpp DEPS rp2350 regs coro pwm)
vtr_test(NAME rp2350_watchdog_test SOURCES tests/rp2350_watchdog_test.cpp DEPS rp2350 regs)
vtr_test(NAME rp2350_i2s_test SOURCES tests/rp2350_i2s_test.cpp
  DEPS rp2350 regs i2s barrier buffer coro pools random)
if(TARGET rp2350_i2s_test)
  target_compile_definitions(rp2350_i2s_test PRIVATE VTR_BARRIER_TRACE)
endif()
vtr_benchmark(NAME rp2350_bench SOURCES benchmarks/rp2350_bench.cpp DEPS rp2350)
vtr_example(NAME rp2350_example SOURCES examples/rp2350_example.cpp DEPS rp2350 regs
  OUTPUT examples/rp2350_example.out FOOTPRINT rp2350)
vtr_example(NAME rp2350_tank SOURCES examples/rp2350_tank.cpp examples/rp2350_tank.hpp
  DEPS rp2350 regs OUTPUT examples/rp2350_tank.out)
vtr_example(NAME rp2350_tank_pico2 SOURCES examples/rp2350_tank_pico2.cpp
  examples/rp2350_tank.hpp DEPS rp2350 regs BOARD arm)
vtr_example(NAME rp2350_gate SOURCES examples/rp2350_gate.cpp
  DEPS rp2350 regs OUTPUT examples/rp2350_gate.out)
vtr_example(NAME rp2350_house SOURCES examples/rp2350_house.cpp examples/rp2350_house.hpp
  DEPS rp2350 regs i2c gpio coro executor pools time core OUTPUT examples/rp2350_house.out)
vtr_example(NAME rp2350_house_pico2 SOURCES examples/rp2350_house_pico2.cpp
  examples/rp2350_house.hpp DEPS rp2350 regs i2c gpio coro executor pools time core
  BOARD arm)

# The Cortex-M33 build: every driver instantiated over the chip's fixed addresses and
# compiled by the constrained profile's compiler (32-bit rules), linked into nothing.
if(VTR_FREESTANDING AND CMAKE_SYSTEM_PROCESSOR STREQUAL "arm")
  add_library(rp2350_target_probe OBJECT tests/target_probe.cpp)
  target_link_libraries(rp2350_target_probe PRIVATE vtr::rp2350 vtr_warnings vtr_profile)
endif()
