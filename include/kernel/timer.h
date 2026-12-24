#pragma once

#include <common/types.h>

#define TIMER_TICK_HZ 100UL

void timer_init(void);
void timer_init_cpu(u32 cpu);
void timer_handle_irq(void);
u64 timer_ticks(void);
u64 timer_counter(void);
u64 timer_frequency(void);
u64 timer_unhandled_irqs(void);
