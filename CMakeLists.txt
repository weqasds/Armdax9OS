cmake_minimum_required(VERSION 3.20)
project(ArmDax9OS LANGUAGES C ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(LINKER_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/arch/arm64/linker.ld")

set(KERNEL_SOURCES
    arch/arm64/boot/start.S
    arch/arm64/boot/entry.S
    arch/arm64/boot/vectors.S
    arch/arm64/boot/boot_mmu.c
    arch/arm64/mm/mmu.c
    arch/arm64/mm/memcpy.S
    arch/arm64/mm/memset.S
    arch/arm64/mm/memmove.S
    arch/arm64/sync/spinlock.c
    arch/arm64/irq/traps.c
    arch/arm64/timer.c
    drivers/uart/pl011.c
    kernel/main.c
    kernel/panic.c
    kernel/printf.c
    kernel/mm/buddy.c
    kernel/mm/slab.c
    kernel/mm/mm.c
    kernel/init_tests.c
)

add_executable(kernel8 ${KERNEL_SOURCES})
set_target_properties(kernel8 PROPERTIES
    SUFFIX ".elf"
    LINK_DEPENDS "${LINKER_SCRIPT}"
)

target_include_directories(kernel8 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_definitions(kernel8 PRIVATE LOG_LEVEL=2)

target_compile_options(kernel8 PRIVATE
    -ffreestanding
    -fno-builtin
    -fno-stack-protector
    -fno-pic
    -fno-pie
    -fno-tree-loop-distribute-patterns
    -mgeneral-regs-only
    -march=armv8-a
    -mcmodel=small
    -Wall
    -Wextra
    -Wno-unused-parameter
    -O2
    -g
)
target_compile_options(kernel8 PRIVATE $<$<COMPILE_LANGUAGE:C>:-std=gnu11>)

target_link_options(kernel8 PRIVATE
    -nostdlib
    -nostartfiles
    -no-pie
    -Wl,-T,${LINKER_SCRIPT}
    -Wl,--gc-sections
    -Wl,-Map,${CMAKE_BINARY_DIR}/kernel8.map
    -Wl,--build-id=none
)
target_link_libraries(kernel8 PRIVATE gcc)

find_program(ARM_OBJCOPY aarch64-linux-gnu-objcopy REQUIRED)
set(KERNEL_IMAGE "${CMAKE_BINARY_DIR}/kernel8.img")
add_custom_command(
    OUTPUT "${KERNEL_IMAGE}"
    COMMAND "${ARM_OBJCOPY}" -O binary "$<TARGET_FILE:kernel8>" "${KERNEL_IMAGE}"
    DEPENDS kernel8
    COMMENT "Generating kernel8.img"
    VERBATIM
)
add_custom_target(kernel_image ALL DEPENDS "${KERNEL_IMAGE}")
add_dependencies(kernel_image kernel8)
