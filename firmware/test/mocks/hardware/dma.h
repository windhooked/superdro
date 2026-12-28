#ifndef MOCK_HARDWARE_DMA_H
#define MOCK_HARDWARE_DMA_H

#include <stdint.h>
#include <stdbool.h>
#include "pico/stdlib.h"

// Single-channel DMA mock. The test plays the role of the DMA engine:
// mock_dma_push() writes one word into the destination ring and advances
// write_addr, wrapping the way a write-ring configured channel does.

typedef struct { uint ring_bits; } dma_channel_config;
typedef struct { uint32_t write_addr; } dma_channel_hw_t;
typedef struct { dma_channel_hw_t ch[1]; } dma_hw_t;

#define DMA_SIZE_32   2
#define DREQ_PIO0_RX0 4

static dma_hw_t  _mock_dma_hw;
static uint32_t *_mock_dma_base;
static uint32_t  _mock_dma_words;
static uint32_t  _mock_dma_pos;
#define dma_hw (&_mock_dma_hw)

// spindle.c is a separate translation unit, so it hands its ring to the test here.
extern void (*_mock_dma_push)(uint32_t word);

static void _mock_dma_push_impl(uint32_t word) {
    _mock_dma_base[_mock_dma_pos] = word;
    _mock_dma_pos = (_mock_dma_pos + 1) % _mock_dma_words;
    _mock_dma_hw.ch[0].write_addr =
        (uint32_t)(uintptr_t)&_mock_dma_base[_mock_dma_pos];
}

static inline int dma_claim_unused_channel(bool required) { (void)required; return 0; }
static inline dma_channel_config dma_channel_get_default_config(uint ch) {
    (void)ch; return (dma_channel_config){0};
}
static inline void channel_config_set_transfer_data_size(dma_channel_config *c, int size) { (void)c; (void)size; }
static inline void channel_config_set_read_increment(dma_channel_config *c, bool incr) { (void)c; (void)incr; }
static inline void channel_config_set_write_increment(dma_channel_config *c, bool incr) { (void)c; (void)incr; }
static inline void channel_config_set_dreq(dma_channel_config *c, uint dreq) { (void)c; (void)dreq; }
static inline void channel_config_set_ring(dma_channel_config *c, bool write, uint bits) {
    (void)write; c->ring_bits = bits;
}
static inline void dma_channel_configure(uint ch, const dma_channel_config *c,
                                         uint32_t *write_addr, const volatile void *read_addr,
                                         uint32_t count, bool trigger) {
    (void)read_addr; (void)count; (void)trigger;
    _mock_dma_base  = write_addr;
    _mock_dma_words = (1u << c->ring_bits) / sizeof(uint32_t);
    _mock_dma_pos   = 0;
    _mock_dma_hw.ch[ch].write_addr = (uint32_t)(uintptr_t)write_addr;
    _mock_dma_push = _mock_dma_push_impl;
}

#endif // MOCK_HARDWARE_DMA_H
