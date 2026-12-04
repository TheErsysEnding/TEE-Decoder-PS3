#include <assert.h>
#include <stdio.h>
#include "../common/vp9_parse.c"
#include "../common/vp9_tables.c"

/* Unmodified 3.13--3.16 reader as differential oracle. */
static int baseline_read(vp9_bool *b, int prob)
{
    if (b->count < 0) bool_fill(b);
    uint32_t split = 1 + (((uint32_t)(uint16_t)(b->range - 1) * (uint32_t)(uint16_t)prob) >> 8);
    uint32_t bigsplit = split << 24, bit = b->value >= bigsplit;
    uint32_t range = bit ? b->range - split : split;
    uint32_t value = bit ? b->value - bigsplit : b->value;
    int shift = __builtin_clz(range) - 24;
    b->range = range << shift;
    b->value = value << shift;
    b->count -= shift;
    return (int)bit;
}
static uint32_t rng = 0x0317c0de;
static uint32_t next(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }
static unsigned long tests;
static void compare(vp9_bool *a, vp9_bool *b, int prob)
{
    int old = baseline_read(a, prob), candidate = vp9_read(b, prob);
    assert(old == candidate && a->range == b->range && a->value == b->value &&
           a->count == b->count && a->pos == b->pos);
    tests++;
}
int main(void)
{
    uint8_t src[128];
    for (int i = 0; i < 128; i++) src[i] = (uint8_t)next();
    /* Every normalized range and valid probability; threshold boundaries and
       random values, including all normal non-refill count states. */
    for (unsigned r = 128; r <= 255; r++) for (int p = 1; p <= 255; p++)
        for (int count = 0; count < 32; count++) {
            uint32_t split = (1 + ((r - 1) * p >> 8)) << 24;
            uint32_t values[] = {0, 1, split - 1, split, split + 1, UINT32_MAX, next(), next()};
            for (int i = 0; i < 8; i++) {
                vp9_bool a = {.src = src, .range = r, .count = count, .value = values[i], .end = 128}, b = a;
                compare(&a, &b, p);
            }
        }
    /* Chained decisions exercise refills, short tails, padding and all bit
       probabilities; fixed seed makes the sequence reproducible. */
    for (int length = 1; length <= 128; length++) for (int run = 0; run < 100; run++) {
        vp9_bool a = {.src = src}, b;
        bool_init(&a, 0, length); b = a;
        for (int i = 0; i < 1024; i++) compare(&a, &b, (int)(next() % 255) + 1);
    }
    printf("PASS: %lu general-reader differential decisions, including refill/end padding\n", tests);
    return 0;
}
