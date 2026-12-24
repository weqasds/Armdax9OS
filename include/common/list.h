#pragma once

#include <common/macro.h>
#include <common/types.h>

struct list_head {
    struct list_head *next;
    struct list_head *prev;
};

static inline void init_list_head(struct list_head *list)
{
    list->next = list;
    list->prev = list;
}

static inline void list_add(struct list_head *node, struct list_head *head)
{
    struct list_head *next = head->next;

    node->next = next;
    node->prev = head;
    next->prev = node;
    head->next = node;
}

static inline void list_add_tail(struct list_head *node, struct list_head *head)
{
    list_add(node, head->prev);
}

static inline void list_del(struct list_head *node)
{
    node->prev->next = node->next;
    node->next->prev = node->prev;
    node->next = NULL;
    node->prev = NULL;
}

static inline void list_del_init(struct list_head *node)
{
    list_del(node);
    init_list_head(node);
}

static inline int list_empty(const struct list_head *head)
{
    return head->next == head;
}

static inline void list_move_tail(struct list_head *node, struct list_head *head)
{
    list_del(node);
    list_add_tail(node, head);
}

#define list_entry(ptr, type, member) container_of(ptr, type, member)

#define list_first_entry(head, type, member) \
    list_entry((head)->next, type, member)

#define list_last_entry(head, type, member) \
    list_entry((head)->prev, type, member)

#define list_next_entry(pos, member) \
    list_entry((pos)->member.next, typeof(*(pos)), member)

#define list_for_each_entry(pos, head, member)                         \
    for (pos = list_first_entry(head, typeof(*pos), member);           \
         &(pos)->member != (head);                                     \
         pos = list_next_entry(pos, member))
