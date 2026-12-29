#pragma once
#include <stdatomic.h>
#include <stdint.h>
#include <stddef.h>

enum MediaKind { CAPTURE = 1, ENCODER, DECODER };

typedef struct {
    atomic_int busy;
    uint32_t generation;
    enum MediaKind kind;
    void *ptr;
} MediaSlot;

static MediaSlot media_slots[16];

static void media_release(MediaSlot *slot)
{
    atomic_store_explicit(&slot->busy, 0, memory_order_release);
}

static uint64_t media_register(void *ptr, enum MediaKind kind)
{
    for (size_t i = 0; i < sizeof(media_slots) / sizeof(*media_slots); i++) {
        MediaSlot *slot = &media_slots[i];
        if (atomic_exchange_explicit(&slot->busy, 1, memory_order_acquire)) continue;
        if (slot->ptr) {
            media_release(slot);
            continue;
        }
        if (++slot->generation == 0) slot->generation = 1;
        slot->kind = kind;
        slot->ptr = ptr;
        uint64_t handle = ((uint64_t)slot->generation << 32) | (kind << 16) | (i + 1);
        media_release(slot);
        return handle;
    }
    return 0;
}

static MediaSlot *media_acquire(uint64_t handle, enum MediaKind kind)
{
    uint32_t index = handle & 0xffff;
    if (index == 0 || index > sizeof(media_slots) / sizeof(*media_slots)) return NULL;
    if (((handle >> 16) & 0xffff) != kind) return NULL;
    MediaSlot *slot = &media_slots[index - 1];
    while (atomic_exchange_explicit(&slot->busy, 1, memory_order_acquire)) {}
    if (slot->ptr && slot->kind == kind && slot->generation == handle >> 32) return slot;
    media_release(slot);
    return NULL;
}

static void *media_remove(uint64_t handle, enum MediaKind kind)
{
    MediaSlot *slot = media_acquire(handle, kind);
    if (!slot) return NULL;
    void *ptr = slot->ptr;
    slot->ptr = NULL;
    media_release(slot);
    return ptr;
}
