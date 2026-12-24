#pragma once

#include <common/types.h>
#include <mm/slab.h>

void *kmalloc(size_t size);
void *kzalloc(size_t size);
void kfree(void *ptr);
