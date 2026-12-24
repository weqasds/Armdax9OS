#pragma once

#include <common/types.h>

enum kobject_type {
    KOBJ_NONE = 0,
    KOBJ_ENDPOINT,
    KOBJ_THREAD,
};

struct kobject {
    enum kobject_type type;
    u32 refcount;
};

#define CAP_MAX_SLOTS 16
#define CAP_RIGHT_SEND (1U << 0)
#define CAP_RIGHT_RECV (1U << 1)

struct capability {
    struct kobject *object;
    u32 rights;
};

static inline void kobject_init(struct kobject *object, enum kobject_type type)
{
    object->type = type;
    object->refcount = 1;
}
