#pragma once

#include <common/types.h>

enum kobject_type {
    KOBJ_NONE = 0,
    KOBJ_ENDPOINT,
    KOBJ_THREAD,
    KOBJ_CONSOLE,
};

struct kobject {
    enum kobject_type type;
    u32 refcount;
};

struct console_object {
    struct kobject object;
};

#define CAP_MAX_SLOTS 16
#define CAP_RIGHT_SEND (1U << 0)
#define CAP_RIGHT_RECV (1U << 1)
#define CAP_RIGHT_CONSOLE (1U << 2)

struct capability {
    struct kobject *object;
    u32 rights;
};

static inline void kobject_init(struct kobject *object, enum kobject_type type)
{
    object->type = type;
    object->refcount = 1;
}

/* Reference changes are serialized by scheduler_lock. */
void kobject_get(struct kobject *object);
void kobject_put(struct kobject *object);
u64 kobject_destroyed_count(void);
