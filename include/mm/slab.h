#pragma once

#include <common/types.h>

void slab_init(void);
void *slab_alloc(size_t size);
void slab_free(void *ptr);
