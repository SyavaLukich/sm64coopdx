#ifndef P2P_TEST_DYNOS_CMAP_H
#define P2P_TEST_DYNOS_CMAP_H
/* Сигнатуры 1-в-1 из настоящего data/dynos_cmap.cpp.h.
 * Реализация для harness'ов — простой массив в harness_common.c. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void* hmap_create(bool useUnordered);
void* hmap_get(void* map, int64_t k);
void hmap_put(void* map, int64_t k, void* v);
void hmap_del(void* map, int64_t k);
void hmap_clear(void* map);
void hmap_destroy(void* map);
size_t hmap_len(void* map);

void* hmap_begin(void* map);
void* hmap_next(void* map);

#endif
