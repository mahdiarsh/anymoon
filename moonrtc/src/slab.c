#include "moonrtc_internal.h"

#include <string.h>

void moonrtc_slab_init(moonrtc_slab_t *slab)
{
    if (!slab) {
        return;
    }
    atomic_init(&slab->head, 0u);
    atomic_init(&slab->tail, 0u);
    atomic_init(&slab->drops, 0u);
}

uint8_t *moonrtc_slab_acquire_write(moonrtc_slab_t *slab, uint32_t *out_idx)
{
    uint32_t head = atomic_load_explicit(&slab->head, memory_order_relaxed);
    uint32_t tail = atomic_load_explicit(&slab->tail, memory_order_acquire);
    if ((head - tail) >= MOONRTC_SLAB_SLOTS) {
        atomic_fetch_add_explicit(&slab->drops, 1u, memory_order_relaxed);
        return NULL;
    }
    *out_idx = head;
    return slab->slots[head & MOONRTC_SLAB_MASK].data;
}

void moonrtc_slab_commit_write_ex(moonrtc_slab_t *slab,
                                  uint32_t idx,
                                  uint16_t len,
                                  uint8_t hdr_len,
                                  uint8_t twcc_offset,
                                  uint64_t enqueue_ms)
{
    moonrtc_slab_slot_t *slot = &slab->slots[idx & MOONRTC_SLAB_MASK];
    slot->len = len;
    slot->hdr_len = hdr_len;
    slot->twcc_offset = twcc_offset;
    slot->enqueue_ms = enqueue_ms;
    atomic_store_explicit(&slab->head, idx + 1u, memory_order_release);
}

void moonrtc_slab_commit_write(moonrtc_slab_t *slab, uint32_t idx, uint16_t len, uint64_t enqueue_ms)
{
    moonrtc_slab_commit_write_ex(slab, idx, len, 0u, 0u, enqueue_ms);
}

moonrtc_slab_slot_t *moonrtc_slab_peek_slot(moonrtc_slab_t *slab, uint32_t *out_idx)
{
    uint32_t tail = atomic_load_explicit(&slab->tail, memory_order_relaxed);
    uint32_t head = atomic_load_explicit(&slab->head, memory_order_acquire);
    if (tail == head) {
        return NULL;
    }
    *out_idx = tail;
    return &slab->slots[tail & MOONRTC_SLAB_MASK];
}

const uint8_t *moonrtc_slab_peek_read(moonrtc_slab_t *slab, uint32_t *out_idx, uint16_t *out_len, uint64_t *out_enqueue_ms)
{
    moonrtc_slab_slot_t *slot = moonrtc_slab_peek_slot(slab, out_idx);
    if (!slot) {
        return NULL;
    }
    *out_len = slot->len;
    if (out_enqueue_ms) {
        *out_enqueue_ms = slot->enqueue_ms;
    }
    return slot->data;
}

void moonrtc_slab_release_read(moonrtc_slab_t *slab, uint32_t idx)
{
    atomic_store_explicit(&slab->tail, idx + 1u, memory_order_release);
}
