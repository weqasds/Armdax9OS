#include <arch/arm64/mmu.h>
#include <arch/arm64/system.h>
#include <common/macro.h>
#include <drivers/uart.h>
#include <platform/raspi3.h>

/*
 * Once a user address space owns TTBR0, kernel drivers must reach MMIO
 * through the high-half direct map rather than the low physical alias.
 */
#define UART_DR (KBASE + RASPI3_PL011_BASE + 0x00)
#define UART_FR (KBASE + RASPI3_PL011_BASE + 0x18)
#define UART_IBRD (KBASE + RASPI3_PL011_BASE + 0x24)
#define UART_FBRD (KBASE + RASPI3_PL011_BASE + 0x28)
#define UART_LCRH (KBASE + RASPI3_PL011_BASE + 0x2c)
#define UART_CR (KBASE + RASPI3_PL011_BASE + 0x30)
#define UART_IMSC (KBASE + RASPI3_PL011_BASE + 0x38)
#define UART_ICR (KBASE + RASPI3_PL011_BASE + 0x44)
#define GPIO_FSEL1 (KBASE + RASPI3_GPFSEL1)

#define UART_FR_BUSY (1U << 3)
#define UART_FR_RXFE (1U << 4)
#define UART_FR_TXFF (1U << 5)

static void putc_raw(char ch)
{
    while (mmio_read32(UART_FR) & UART_FR_TXFF) {
    }
    mmio_write32(UART_DR, (u32)(u8)ch);
}

void uart_init(void)
{
    u32 selector = mmio_read32(GPIO_FSEL1);
    u32 integer_divisor = (u32)(PL011_CLOCK_HZ / (16UL * PL011_BAUD_RATE));
    u32 fractional_divisor =
        (u32)(((PL011_CLOCK_HZ % (16UL * PL011_BAUD_RATE)) * 64UL +
               (8UL * PL011_BAUD_RATE)) /
              (16UL * PL011_BAUD_RATE));

    mmio_write32(UART_CR, 0);

    selector &= ~((7U << 12) | (7U << 15));
    selector |= (4U << 12) | (4U << 15); /* GPIO14/15 ALT0 = PL011 TXD/RXD */
    mmio_write32(GPIO_FSEL1, selector);

    mmio_write32(UART_ICR, 0x7ff);
    mmio_write32(UART_IBRD, integer_divisor);
    mmio_write32(UART_FBRD, fractional_divisor & 0x3f);
    mmio_write32(UART_LCRH, (3U << 5) | (1U << 4)); /* 8N1 + FIFO */
    mmio_write32(UART_IMSC, 0);
    mmio_write32(UART_CR, (1U << 0) | (1U << 8) | (1U << 9));
    dsb_sy();
    isb();
}

void uart_putc(char ch)
{
    if (ch == '\n') {
        putc_raw('\r');
    }
    putc_raw(ch);
}

void uart_puts(const char *str)
{
    while (*str != '\0') {
        uart_putc(*str++);
    }
}

int uart_rx_ready(void)
{
    return (mmio_read32(UART_FR) & UART_FR_RXFE) == 0;
}

int uart_getc(void)
{
    while (!uart_rx_ready()) {
    }
    return (int)(mmio_read32(UART_DR) & 0xff);
}
