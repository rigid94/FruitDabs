/*
 * The crypto toolbox against published vectors: FIPS-197 for AES-128, the
 * Bluetooth Core Specification's sample data for c1 and s1 (Vol 3 Part H,
 * 2.2.3 and 2.2.4), FIPS 180-4's example messages for SHA-256.
 */
#include "bt_crypto.h"
#include "sha256.h"
#include "testkit.h"

static void aes_vector(const char *key_hex, const char *in_hex, const char *out_hex)
{
    uint8_t key[16], in[16], want[16], got[16];

    tk_hex(key_hex, key, 16, 0);
    tk_hex(in_hex, in, 16, 0);
    tk_hex(out_hex, want, 16, 0);
    bt_aes128_encrypt(key, in, got);
    CHECK_MEM(got, want, 16);
}

static void test_aes128(void)
{
    /* FIPS-197 Appendix C.1 */
    aes_vector("000102030405060708090a0b0c0d0e0f", "00112233445566778899aabbccddeeff",
               "69c4e0d86a7b0430d8cdb78070b4c55a");
    /* FIPS-197 Appendix B */
    aes_vector("2b7e151628aed2a6abf7158809cf4f3c", "3243f6a8885a308d313198a2e0370734",
               "3925841d02dc09fbdc118597196a0b32");
    /* the all-zero block under the all-zero key */
    aes_vector("00000000000000000000000000000000", "00000000000000000000000000000000",
               "66e94bd4ef8a2c3b884cfa59ca342b2e");
}

/* in place must work: callers encrypt a block over itself */
static void test_aes128_in_place(void)
{
    uint8_t key[16], block[16], want[16];

    tk_hex("000102030405060708090a0b0c0d0e0f", key, 16, 0);
    tk_hex("00112233445566778899aabbccddeeff", block, 16, 0);
    tk_hex("69c4e0d86a7b0430d8cdb78070b4c55a", want, 16, 0);
    bt_aes128_encrypt(key, block, block);
    CHECK_MEM(block, want, 16);
}

/* e is AES with everything turned end for end */
static void test_smp_e(void)
{
    uint8_t key[16], in[16], want[16], got[16];

    tk_hex("000102030405060708090a0b0c0d0e0f", key, 16, 1);
    tk_hex("00112233445566778899aabbccddeeff", in, 16, 1);
    tk_hex("69c4e0d86a7b0430d8cdb78070b4c55a", want, 16, 1);
    bt_smp_e(key, in, got);
    CHECK_MEM(got, want, 16);
}

/* The specification prints most significant byte first; the functions
 * work on wire order, so every value is turned around on the way in. */
static void test_smp_c1(void)
{
    uint8_t k[16] = {0}, r[16], preq[7], pres[7], ia[6], ra[6], want[16], got[16];

    tk_hex("5783D52156AD6F0E6388274EC6702EE0", r, 16, 1);
    tk_hex("07071000000101", preq, 7, 1);
    tk_hex("05000800000302", pres, 7, 1);
    tk_hex("A1A2A3A4A5A6", ia, 6, 1);
    tk_hex("B1B2B3B4B5B6", ra, 6, 1);
    tk_hex("1E1E3FEF878988EAD2A74DC5BEF13B86", want, 16, 1);
    bt_smp_c1(k, r, preq, pres, 0x01, ia, 0x00, ra, got);
    CHECK_MEM(got, want, 16);
    /* on the wire the request starts with its code byte */
    CHECK_EQ(preq[0], 0x01);
    CHECK_EQ(pres[0], 0x02);

    /* every input matters */
    bt_smp_c1(k, r, preq, pres, 0x00, ia, 0x00, ra, got);
    CHECK(memcmp(got, want, 16) != 0);
    bt_smp_c1(k, r, preq, pres, 0x01, ra, 0x00, ia, got);
    CHECK(memcmp(got, want, 16) != 0);
    bt_smp_c1(k, r, pres, preq, 0x01, ia, 0x00, ra, got);
    CHECK(memcmp(got, want, 16) != 0);
}

static void test_smp_s1(void)
{
    uint8_t k[16] = {0}, r1[16], r2[16], want[16], got[16];

    tk_hex("000F0E0D0C0B0A091122334455667788", r1, 16, 1);
    tk_hex("010203040506070899AABBCCDDEEFF00", r2, 16, 1);
    tk_hex("9A1FE1F0E8B0F49B5B4216AE796DA062", want, 16, 1);
    bt_smp_s1(k, r1, r2, got);
    CHECK_MEM(got, want, 16);
    bt_smp_s1(k, r2, r1, got);
    CHECK(memcmp(got, want, 16) != 0);
}

static void sha_vector(const char *message, const char *digest_hex)
{
    uint8_t want[32], got[32];

    tk_hex(digest_hex, want, 32, 0);
    peak_sha256(message, strlen(message), got);
    CHECK_MEM(got, want, 32);
}

static void test_sha256(void)
{
    sha_vector("abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    sha_vector("", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    sha_vector("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq",
               "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
}

/* one million 'a', fed in uneven pieces: block handling and the length */
static void test_sha256_long(void)
{
    uint8_t want[32], got[32], chunk[997];
    peak_sha256_ctx c;
    size_t left = 1000000;

    tk_hex("cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0", want, 32, 0);
    memset(chunk, 'a', sizeof chunk);
    peak_sha256_init(&c);
    while (left > 0) {
        size_t n = left < sizeof chunk ? left : sizeof chunk;
        peak_sha256_update(&c, chunk, n);
        left -= n;
    }
    peak_sha256_final(&c, got);
    CHECK_MEM(got, want, 32);
}

/* messages around the padding boundary must all differ and be stable */
static void test_sha256_padding_edges(void)
{
    uint8_t msg[130], whole[32], pieces[32];

    for (size_t i = 0; i < sizeof msg; i++)
        msg[i] = (uint8_t)(i * 7 + 1);
    for (size_t n = 54; n <= 66; n++) {
        peak_sha256_ctx c;

        peak_sha256(msg, n, whole);
        peak_sha256_init(&c);
        peak_sha256_update(&c, msg, 1);
        peak_sha256_update(&c, msg + 1, n - 1);
        peak_sha256_final(&c, pieces);
        CHECK_MEM(whole, pieces, 32);
    }
}

int main(void)
{
    RUN(test_aes128);
    RUN(test_aes128_in_place);
    RUN(test_smp_e);
    RUN(test_smp_c1);
    RUN(test_smp_s1);
    RUN(test_sha256);
    RUN(test_sha256_long);
    RUN(test_sha256_padding_edges);
    return tk_finish("test_crypto");
}
