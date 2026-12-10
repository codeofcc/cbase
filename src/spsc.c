#include "spsc.h"
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

void *_spsc_make(size_t element_size, size_t capacity)
{
    if (capacity == 0 || (capacity & (capacity - 1)) != 0 || element_size == 0)
        return NULL;
    /* Ring 头（恰好 2 条 cache line）+ 数据数组，多分配 cache line-1 字节手动对齐，
     * 使 malloc 在无 aligned_alloc 的平台（MSVC 旧模式）也可用。
     * 头占 2 行且对齐 → 数组起始偏移 2*cache_line，天然行对齐。 */
    unsigned char *raw = (unsigned char *)malloc(sizeof(Spsc) + capacity * element_size + SPSC_CACHE_LINE - 1);
    if (!raw)
        return NULL;
    uintptr_t base = ((uintptr_t)raw + SPSC_CACHE_LINE - 1) & ~((uintptr_t)SPSC_CACHE_LINE - 1);
    Spsc *h = (Spsc *)base;
    h->write_pos = 0;
    h->read_pos = 0;
    h->capacity = capacity;
    h->element_size = element_size;
    h->_raw = raw;
    return h + 1;
}

void _spsc_unmake(void *q)
{
    Spsc *h = (Spsc *)q - 1;
    free(h->_raw);
}

void *_spsc_begin_write(void *q, size_t n, size_t element_size)
{
    Spsc *h = (Spsc *)q - 1;
    size_t w = _spsc_load_relaxed(&h->write_pos);   /* 本端序号，单写者独占 */
    size_t r = _spsc_load_acquire(&h->read_pos);    /* 对端序号，消费者发布 */
    size_t free_slots = (r - w - 1) & (h->capacity - 1);
    if (n > free_slots || n > h->capacity - w)      /* 跨数组尾部拒绝，不做两段拷贝 */
        return NULL;
    return (char *)q + w * element_size;
}

void _spsc_end_write(void *q, size_t n)
{
    Spsc *h = (Spsc *)q - 1;
    size_t w = _spsc_load_relaxed(&h->write_pos);
    _spsc_store_release(&h->write_pos, (w + n) & (h->capacity - 1));
}

void *_spsc_begin_read(void *q, size_t n, size_t element_size)
{
    Spsc *h = (Spsc *)q - 1;
    size_t r = _spsc_load_relaxed(&h->read_pos);    /* 本端序号，单读者独占 */
    size_t w = _spsc_load_acquire(&h->write_pos);   /* 对端序号，生产者发布 */
    size_t used_slots = (w - r) & (h->capacity - 1);
    if (n > used_slots || n > h->capacity - r)
        return NULL;
    return (char *)q + r * element_size;
}

void _spsc_end_read(void *q, size_t n)
{
    Spsc *h = (Spsc *)q - 1;
    size_t r = _spsc_load_relaxed(&h->read_pos);
    _spsc_store_release(&h->read_pos, (r + n) & (h->capacity - 1));
}

size_t _spsc_push(void *q, const void *element, size_t element_size)
{
    void *dst = _spsc_begin_write(q, 1, element_size);
    if (!dst)
        return 0;
    memcpy(dst, element, element_size);
    _spsc_end_write(q, 1);
    return 1;
}

size_t _spsc_pop(void *q, void *element, size_t element_size)
{
    void *src = _spsc_begin_read(q, 1, element_size);
    if (!src)
        return 0;
    memcpy(element, src, element_size);
    _spsc_end_read(q, 1);
    return 1;
}

size_t _spsc_write(void *q, const void *src, size_t n, size_t element_size)
{
    void *dst = _spsc_begin_write(q, n, element_size);
    if (!dst)
        return 0;
    memcpy(dst, src, n * element_size);
    _spsc_end_write(q, n);
    return 1;
}

size_t _spsc_read(void *q, void *dst, size_t n, size_t element_size)
{
    void *src = _spsc_begin_read(q, n, element_size);
    if (!src)
        return 0;
    memcpy(dst, src, n * element_size);
    _spsc_end_read(q, n);
    return 1;
}

size_t _spsc_len(const void *q)
{
    const Spsc *h = (const Spsc *)q - 1;
    return (_spsc_load_acquire(&h->write_pos) - _spsc_load_relaxed(&h->read_pos)) & (h->capacity - 1);
}

size_t _spsc_space(const void *q)
{
    const Spsc *h = (const Spsc *)q - 1;
    return (_spsc_load_acquire(&h->read_pos) - _spsc_load_relaxed(&h->write_pos) - 1) & (h->capacity - 1);
}

void spsc_reset(void *q)
{
    Spsc *h = (Spsc *)q - 1;
    _spsc_store_relaxed(&h->write_pos, 0);
    _spsc_store_relaxed(&h->read_pos, 0);
}

size_t spsc_next_pow2(size_t v)
{
    if (v == 0)
        return 1;
    v--;
    v |= v >> 1;
    v |= v >> 2;
    v |= v >> 4;
    v |= v >> 8;
    v |= v >> 16;
#if SIZE_MAX > 0xFFFFFFFFu
    v |= v >> 32;
#endif
    return v + 1;
}
