cmake_minimum_required(VERSION 3.20)
project(ArmDax9OS LANGUAGES C ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

find_program(ARM_OBJCOPY aarch64-linux-gnu-objcopy REQUIRED)

set(KERNEL_LINKER_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/arch/arm64/linker.ld")
set(USER_LINKER_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/user/linker.ld")

set(BAREMETAL_COMPILE_OPTIONS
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

# ---------------------------------------------------------------------------
# First user-space image. It is linked at USER_IMAGE_BASE and embedded into
# the kernel's rodata so the bootstrap can map it into two user address spaces.
# ---------------------------------------------------------------------------
add_executable(user_init.elf
    user/entry.S
    user/main.c
)
set_target_properties(user_init.elf PROPERTIES
    OUTPUT_NAME "user_init"
    SUFFIX ".elf"
    LINK_DEPENDS "${USER_LINKER_SCRIPT}"
)
target_compile_options(user_init.elf PRIVATE ${BAREMETAL_COMPILE_OPTIONS})
target_compile_options(user_init.elf PRIVATE $<$<COMPILE_LANGUAGE:C>:-std=gnu11>)
target_link_options(user_init.elf PRIVATE
    -nostdlib
    -nostartfiles
    -no-pie
    -Wl,-T,${USER_LINKER_SCRIPT}
    -Wl,--gc-sections
    -Wl,--build-id=none
)

set(USER_IMAGE_BIN "${CMAKE_BINARY_DIR}/user_init.bin")
add_custom_command(
    OUTPUT "${USER_IMAGE_BIN}"
    COMMAND "${ARM_OBJCOPY}" -O binary "$<TARGET_FILE:user_init.elf>" "${USER_IMAGE_BIN}"
    DEPENDS user_init.elf
    COMMENT "Generating user_init.bin"
    VERBATIM
)
add_custom_target(user_image ALL DEPENDS "${USER_IMAGE_BIN}")

set(USER_IMAGE_ASM "${CMAKE_BINARY_DIR}/user_image.S")
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/user/user_image.S.in"
    "${USER_IMAGE_ASM}"
    @ONLY
)
set_source_files_properties("${USER_IMAGE_ASM}" PROPERTIES
    GENERATED TRUE
    OBJECT_DEPENDS "${USER_IMAGE_BIN}"
)

# ---------------------------------------------------------------------------
# Microkernel image.
# ---------------------------------------------------------------------------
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
    arch/arm64/sched/context.S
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
    kernel/aspace.c
    kernel/thread.c
    kernel/ipc.c
    kernel/syscall.c
    kernel/microkernel.c
    "${USER_IMAGE_ASM}"
)

add_executable(kernel8 ${KERNEL_SOURCES})
set_target_properties(kernel8 PROPERTIES
    SUFFIX ".elf"
    LINK_DEPENDS "${KERNEL_LINKER_SCRIPT}"
)
add_dependencies(kernel8 user_image)

target_include_directories(kernel8 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_definitions(kernel8 PRIVATE LOG_LEVEL=2)
target_compile_options(kernel8 PRIVATE ${BAREMETAL_COMPILE_OPTIONS})
target_compile_options(kernel8 PRIVATE $<$<COMPILE_LANGUAGE:C>:-std=gnu11>)
target_link_options(kernel8 PRIVATE
    -nostdlib
    -nostartfiles
    -no-pie
    -Wl,-T,${KERNEL_LINKER_SCRIPT}
    -Wl,--gc-sections
    -Wl,-Map,${CMAKE_BINARY_DIR}/kernel8.map
    -Wl,--build-id=none
)
target_link_libraries(kernel8 PRIVATE gcc)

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
