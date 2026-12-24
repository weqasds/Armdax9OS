#pragma once

#include <common/types.h>

void uart_init(void);
void uart_putc(char ch);
void uart_puts(const char *str);
int uart_rx_ready(void);
int uart_getc(void);
