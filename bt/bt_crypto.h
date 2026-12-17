/*
 * AES-128 (encryption of one block) and the Security Manager's functions
 * built on it. The SMP functions take and give every value in wire order:
 * least significant byte first, exactly as the bytes travel in SMP PDUs.
 */
#ifndef BT_CRYPTO_H
#define BT_CRYPTO_H

#include <stdint.h>

/* FIPS-197, byte order as in FIPS-197 (most significant byte first). */
void bt_aes128_encrypt(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]);

/* The security function e. */
void bt_smp_e(const uint8_t key[16], const uint8_t plain[16], uint8_t out[16]);

/* The confirm value: k, r, the Pairing Request and Response as sent and
 * received (7 bytes each, code byte first), initiator address type and
 * address, responder address type and address. */
void bt_smp_c1(const uint8_t k[16], const uint8_t r[16], const uint8_t preq[7],
               const uint8_t pres[7], uint8_t iat, const uint8_t ia[6], uint8_t rat,
               const uint8_t ra[6], uint8_t out[16]);

/* The short-term key: r1 is the responder's random, r2 the initiator's. */
void bt_smp_s1(const uint8_t k[16], const uint8_t r1[16], const uint8_t r2[16], uint8_t out[16]);

#endif
