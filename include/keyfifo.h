// Single-producer (main loop) / single-consumer (I2C ISR) key code ring buffer.
#pragma once

#include <stdint.h>

#include "protocol.h"

#if (KM_FIFO_SIZE & (KM_FIFO_SIZE - 1)) != 0 || KM_FIFO_SIZE > 128
#error "KM_FIFO_SIZE must be a power of two <= 128"
#endif

typedef struct {
    uint8_t buf[KM_FIFO_SIZE];
    volatile uint8_t head; // written by producer only
    volatile uint8_t tail; // written by consumer only
    volatile uint8_t overflow;
} KeyFifo;

static inline uint8_t keyfifo_count(const KeyFifo *f)
{
    return (uint8_t)(f->head - f->tail);
}

static inline void keyfifo_push(KeyFifo *f, uint8_t code)
{
    if (keyfifo_count(f) >= KM_FIFO_SIZE) {
        f->overflow = 1;
        return;
    }
    f->buf[f->head & (KM_FIFO_SIZE - 1)] = code;
    f->head = (uint8_t)(f->head + 1);
}

static inline uint8_t keyfifo_peek(const KeyFifo *f, uint8_t offset)
{
    if (offset >= keyfifo_count(f))
        return KM_KEY_NONE;
    return f->buf[(uint8_t)(f->tail + offset) & (KM_FIFO_SIZE - 1)];
}

static inline void keyfifo_drop(KeyFifo *f, uint8_t n)
{
    uint8_t count = keyfifo_count(f);
    if (n > count)
        n = count;
    f->tail = (uint8_t)(f->tail + n);
}
