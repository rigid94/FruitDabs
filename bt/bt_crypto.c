#include <string.h>

#include "bt_crypto.h"

/* ---- AES-128, encryption only (FIPS-197) ---------------------------------- */

static uint8_t sbox[256];
static int sbox_ready;

static uint8_t rotl8(uint8_t x, int n)
{
    return (uint8_t)((x << n) | (x >> (8 - n)));
}

/* The S-box is computed rather than typed in: the inverse in GF(2^8)
 * followed by the affine transform (FIPS-197 section 5.1.1). p walks the
 * field by multiplying by 3 while q walks it by dividing by 3, so q is
 * always the inverse of p. */
static void sbox_build(void)
{
    uint8_t p = 1, q = 1;

    do {
        p = (uint8_t)(p ^ (p << 1) ^ ((p & 0x80) ? 0x1B : 0));
        q ^= (uint8_t)(q << 1);
        q ^= (uint8_t)(q << 2);
        q ^= (uint8_t)(q << 4);
        if (q & 0x80)
            q ^= 0x09;
        sbox[p] = (uint8_t)(q ^ rotl8(q, 1) ^ rotl8(q, 2) ^ rotl8(q, 3) ^ rotl8(q, 4) ^ 0x63);
    } while (p != 1);
    sbox[0] = 0x63;
    sbox_ready = 1;
}

static uint8_t xtime(uint8_t x)
{
    return (uint8_t)((x << 1) ^ ((x & 0x80) ? 0x1B : 0));
}

void bt_aes128_encrypt(const uint8_t key[16], const uint8_t in[16], uint8_t out[16])
{
    uint8_t rk[176];
    uint8_t s[16], t[16];
    uint8_t rcon = 1;

    if (!sbox_ready)
        sbox_build();

    /* key expansion: 11 round keys of 16 bytes */
    memcpy(rk, key, 16);
    for (int i = 16; i < 176; i += 4) {
        uint8_t w[4] = {rk[i - 4], rk[i - 3], rk[i - 2], rk[i - 1]};

        if (i % 16 == 0) {
            uint8_t first = w[0];
            w[0] = (uint8_t)(sbox[w[1]] ^ rcon);
            w[1] = sbox[w[2]];
            w[2] = sbox[w[3]];
            w[3] = sbox[first];
            rcon = xtime(rcon);
        }
        for (int j = 0; j < 4; j++)
            rk[i + j] = (uint8_t)(rk[i - 16 + j] ^ w[j]);
    }

    /* the state is held column by column: s[4 * column + row] */
    for (int i = 0; i < 16; i++)
        s[i] = (uint8_t)(in[i] ^ rk[i]);
    for (int round = 1; round <= 10; round++) {
        /* SubBytes and ShiftRows together */
        for (int c = 0; c < 4; c++)
            for (int r = 0; r < 4; r++)
                t[4 * c + r] = sbox[s[4 * ((c + r) % 4) + r]];
        if (round < 10) {
            /* MixColumns */
            for (int c = 0; c < 4; c++) {
                const uint8_t *a = t + 4 * c;
                uint8_t all = (uint8_t)(a[0] ^ a[1] ^ a[2] ^ a[3]);

                s[4 * c + 0] = (uint8_t)(a[0] ^ all ^ xtime((uint8_t)(a[0] ^ a[1])));
                s[4 * c + 1] = (uint8_t)(a[1] ^ all ^ xtime((uint8_t)(a[1] ^ a[2])));
                s[4 * c + 2] = (uint8_t)(a[2] ^ all ^ xtime((uint8_t)(a[2] ^ a[3])));
                s[4 * c + 3] = (uint8_t)(a[3] ^ all ^ xtime((uint8_t)(a[3] ^ a[0])));
            }
        } else {
            memcpy(s, t, 16);
        }
        for (int i = 0; i < 16; i++)
            s[i] ^= rk[16 * round + i];
    }
    memcpy(out, s, 16);
}

/* ---- Security Manager functions (Core Vol 3 Part H 2.2) ------------------- */

/* SMP carries values least significant byte first; AES works most
 * significant byte first. e turns key and block around on the way in and
 * the result around on the way out. */
void bt_smp_e(const uint8_t key[16], const uint8_t plain[16], uint8_t out[16])
{
    uint8_t k[16], p[16], c[16];

    for (int i = 0; i < 16; i++) {
        k[i] = key[15 - i];
        p[i] = plain[15 - i];
    }
    bt_aes128_encrypt(k, p, c);
    for (int i = 0; i < 16; i++)
        out[i] = c[15 - i];
}

void bt_smp_c1(const uint8_t k[16], const uint8_t r[16], const uint8_t preq[7],
               const uint8_t pres[7], uint8_t iat, const uint8_t ia[6], uint8_t rat,
               const uint8_t ra[6], uint8_t out[16])
{
    uint8_t p1[16], p2[16], x[16];

    /* p1 = pres || preq || rat || iat, written here from its low end */
    p1[0] = iat;
    p1[1] = rat;
    memcpy(p1 + 2, preq, 7);
    memcpy(p1 + 9, pres, 7);
    /* p2 = padding || ia || ra, from its low end */
    memcpy(p2, ra, 6);
    memcpy(p2 + 6, ia, 6);
    memset(p2 + 12, 0, 4);

    for (int i = 0; i < 16; i++)
        x[i] = (uint8_t)(r[i] ^ p1[i]);
    bt_smp_e(k, x, x);
    for (int i = 0; i < 16; i++)
        x[i] ^= p2[i];
    bt_smp_e(k, x, out);
}

void bt_smp_s1(const uint8_t k[16], const uint8_t r1[16], const uint8_t r2[16], uint8_t out[16])
{
    uint8_t x[16];

    /* r' = the low half of r1 above the low half of r2 */
    memcpy(x, r2, 8);
    memcpy(x + 8, r1, 8);
    bt_smp_e(k, x, out);
}
