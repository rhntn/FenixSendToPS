/* Compact QR Code generator (Byte mode, ECC-L, Version 1..4) for PS3 File Manager.
 * Supports payloads up to 78 bytes (plenty for http://xxx.xxx.xxx.xxx:8080/). */
#include "qr.h"
#include <string.h>

typedef struct {
    int ver;
    int size;
    int data_cw;
    int ecc_cw;
    int align_pos;
} qr_spec_t;

static const qr_spec_t specs[] = {
    { 1, 21, 19,  7,  0 },
    { 2, 25, 34, 10, 18 },
    { 3, 29, 55, 15, 22 },
    { 4, 33, 80, 20, 26 },
};

static uint8_t gf_mul(uint8_t x, uint8_t y)
{
    uint8_t r = 0;
    for (int i = 0; i < 8; i++) {
        if (y & 1) r ^= x;
        int hi = x & 0x80;
        x <<= 1;
        if (hi) x ^= 0x1D;
        y >>= 1;
    }
    return r;
}

static void rs_compute(const uint8_t *data, int data_len, int ecc_len, uint8_t *ecc)
{
    uint8_t gen[32];
    if (ecc_len < 1 || ecc_len > (int)sizeof(gen)) return;
    memset(gen, 0, sizeof(gen));
    gen[ecc_len - 1] = 1;
    uint8_t root = 1;
    for (int i = 0; i < ecc_len; i++) {
        for (int j = 0; j < ecc_len; j++) {
            gen[j] = gf_mul(gen[j], root);
            if (j + 1 < ecc_len) gen[j] ^= gen[j + 1];
        }
        root = gf_mul(root, 0x02);
    }

    memset(ecc, 0, ecc_len);
    for (int i = 0; i < data_len; i++) {
        uint8_t factor = data[i] ^ ecc[0];
        memmove(ecc, ecc + 1, ecc_len - 1);
        ecc[ecc_len - 1] = 0;
        for (int j = 0; j < ecc_len; j++)
            ecc[j] ^= gf_mul(gen[j], factor);
    }
}

static void set_mod(uint8_t *m, uint8_t *is_fn, int sz, int x, int y, int dark)
{
    if (x < 0 || y < 0 || x >= sz || y >= sz) return;
    m[y * sz + x] = dark ? 1 : 0;
    is_fn[y * sz + x] = 1;
}

static void draw_finder(uint8_t *m, uint8_t *is_fn, int sz, int cx, int cy)
{
    for (int dy = -4; dy <= 4; dy++) {
        for (int dx = -4; dx <= 4; dx++) {
            int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
            int dist = adx > ady ? adx : ady;
            int dark = (dist != 2 && dist != 4);
            set_mod(m, is_fn, sz, cx + dx, cy + dy, dark);
        }
    }
}

static void draw_align(uint8_t *m, uint8_t *is_fn, int sz, int cx, int cy)
{
    for (int dy = -2; dy <= 2; dy++) {
        for (int dx = -2; dx <= 2; dx++) {
            int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
            int dist = adx > ady ? adx : ady;
            set_mod(m, is_fn, sz, cx + dx, cy + dy, dist != 1);
        }
    }
}

static void draw_format(uint8_t *m, int sz, int mask)
{
    /* ECC-L = 01, format = (01 << 3) | mask */
    uint32_t data = (1 << 3) | (mask & 7);
    uint32_t rem = data << 10;
    for (int i = 14; i >= 10; i--) {
        if ((rem >> i) & 1) rem ^= (0x537U << (i - 10));
    }
    uint32_t bits = ((data << 10) | rem) ^ 0x5412U;

    /* Copy 1: top-left (bit 14 at (0,8) .. bit 0 at (8,0)) */
    for (int i = 0; i <= 5; i++) m[8 * sz + i] = (bits >> (14 - i)) & 1;
    m[8 * sz + 7] = (bits >> 8) & 1;
    m[8 * sz + 8] = (bits >> 7) & 1;
    m[7 * sz + 8] = (bits >> 6) & 1;
    for (int i = 0; i <= 5; i++) m[(5 - i) * sz + 8] = (bits >> i) & 1;

    /* Copy 2: bottom-left (bit 14..8) & top-right (bit 7..0) */
    for (int i = 0; i < 7; i++) m[(sz - 1 - i) * sz + 8] = (bits >> (14 - i)) & 1;
    for (int i = 0; i < 8; i++) m[8 * sz + (sz - 8 + i)] = (bits >> (7 - i)) & 1;
    m[(sz - 8) * sz + 8] = 1;
}

static int apply_mask(int mask, int x, int y)
{
    switch (mask) {
    case 0: return ((x + y) % 2) == 0;
    case 1: return (y % 2) == 0;
    case 2: return (x % 3) == 0;
    case 3: return ((x + y) % 3) == 0;
    case 4: return (((y / 2) + (x / 3)) % 2) == 0;
    case 5: return ((x * y) % 2 + (x * y) % 3) == 0;
    case 6: return ((((x * y) % 2) + ((x * y) % 3)) % 2) == 0;
    case 7: return ((((x + y) % 2) + ((x * y) % 3)) % 2) == 0;
    }
    return 0;
}

static int penalty_score(const uint8_t *m, int sz)
{
    int pen = 0;
    for (int y = 0; y < sz; y++) {
        int run = 1;
        for (int x = 1; x < sz; x++) {
            if (m[y * sz + x] == m[y * sz + x - 1]) run++;
            else { if (run >= 5) pen += 3 + (run - 5); run = 1; }
        }
        if (run >= 5) pen += 3 + (run - 5);
    }
    for (int x = 0; x < sz; x++) {
        int run = 1;
        for (int y = 1; y < sz; y++) {
            if (m[y * sz + x] == m[(y - 1) * sz + x]) run++;
            else { if (run >= 5) pen += 3 + (run - 5); run = 1; }
        }
        if (run >= 5) pen += 3 + (run - 5);
    }
    for (int y = 0; y < sz - 1; y++) {
        for (int x = 0; x < sz - 1; x++) {
            int c = m[y * sz + x];
            if (c == m[y * sz + x + 1] && c == m[(y + 1) * sz + x] && c == m[(y + 1) * sz + x + 1]) pen += 3;
        }
    }
    return pen;
}

int qr_encode(const char *text, uint8_t *out_modules)
{
    if (!text || !out_modules) return 0;
    size_t length = strnlen(text, 79);
    if (length > 78) return 0;
    int len = (int)length;
    const qr_spec_t *sp = NULL;
    for (int i = 0; i < 4; i++) {
        if (len + 2 <= specs[i].data_cw) { sp = &specs[i]; break; }
    }
    if (!sp || sp->data_cw + sp->ecc_cw > 104) return 0;

    uint8_t cw[104];
    memset(cw, 0, sizeof(cw));
    /* Byte mode: 0100 (4 bits), length (8 bits), payload, 0000 terminator */
    int bitpos = 0;
    #define PUT_BITS(val, nbits) do { \
        for (int _b = (nbits) - 1; _b >= 0; _b--) { \
            if (((val) >> _b) & 1) cw[bitpos >> 3] |= (uint8_t)(1 << (7 - (bitpos & 7))); \
            bitpos++; \
        } \
    } while (0)

    PUT_BITS(0x4, 4);
    PUT_BITS(len, 8);
    for (int i = 0; i < len; i++) PUT_BITS((uint8_t)text[i], 8);
    int rem_bits = sp->data_cw * 8 - bitpos;
    int term = rem_bits < 4 ? rem_bits : 4;
    PUT_BITS(0, term);
    while (bitpos & 7) PUT_BITS(0, 1);

    int bytepos = bitpos >> 3;
    uint8_t pad[2] = { 0xEC, 0x11 };
    int pi = 0;
    while (bytepos < sp->data_cw) {
        cw[bytepos++] = pad[pi];
        pi ^= 1;
    }
    rs_compute(cw, sp->data_cw, sp->ecc_cw, cw + sp->data_cw);

    int sz = sp->size;
    uint8_t base[33 * 33], is_fn[33 * 33];
    memset(base, 0, sizeof(base));
    memset(is_fn, 0, sizeof(is_fn));

    draw_finder(base, is_fn, sz, 3, 3);
    draw_finder(base, is_fn, sz, sz - 4, 3);
    draw_finder(base, is_fn, sz, 3, sz - 4);
    if (sp->align_pos) draw_align(base, is_fn, sz, sp->align_pos, sp->align_pos);

    for (int i = 8; i < sz - 8; i++) {
        set_mod(base, is_fn, sz, i, 6, (i % 2) == 0);
        set_mod(base, is_fn, sz, 6, i, (i % 2) == 0);
    }
    /* reserve format info */
    for (int i = 0; i < 9; i++) {
        is_fn[8 * sz + i] = 1;
        is_fn[i * sz + 8] = 1;
    }
    for (int i = 0; i < 8; i++) {
        is_fn[8 * sz + (sz - 1 - i)] = 1;
        is_fn[(sz - 1 - i) * sz + 8] = 1;
    }
    set_mod(base, is_fn, sz, 8, sz - 8, 1);

    /* place data+ecc bits */
    int total_bits = (sp->data_cw + sp->ecc_cw) * 8;
    int bi = 0;
    for (int right = sz - 1; right >= 1; right -= 2) {
        if (right == 6) right = 5;
        for (int vert = 0; vert < sz; vert++) {
            for (int j = 0; j < 2; j++) {
                int x = right - j;
                int upward = ((right + 1) & 2) == 0;
                int y = upward ? (sz - 1 - vert) : vert;
                if (!is_fn[y * sz + x] && bi < total_bits) {
                    int bit = (cw[bi >> 3] >> (7 - (bi & 7))) & 1;
                    base[y * sz + x] = (uint8_t)bit;
                    bi++;
                }
            }
        }
    }

    int best_mask = 0, best_pen = 0x7FFFFFFF;
    uint8_t cand[33 * 33];
    for (int m = 0; m < 8; m++) {
        memcpy(cand, base, sz * sz);
        for (int y = 0; y < sz; y++) {
            for (int x = 0; x < sz; x++) {
                if (!is_fn[y * sz + x] && apply_mask(m, x, y)) cand[y * sz + x] ^= 1;
            }
        }
        draw_format(cand, sz, m);
        int pen = penalty_score(cand, sz);
        if (pen < best_pen) {
            best_pen = pen;
            best_mask = m;
            memcpy(out_modules, cand, sz * sz);
        }
    }
    (void)best_mask;
    return sz;
}
