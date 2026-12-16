#ifndef CRYPTO_UTIL_H
#define CRYPTO_UTIL_H

#include <stddef.h>
#include <stdint.h>

/* SHA-256 and HMAC-SHA256 */
void sha256_hash(const uint8_t *data, size_t len, uint8_t out[32]);
void hmac_sha256(const uint8_t *key, size_t key_len,
                 const uint8_t *data, size_t data_len,
                 uint8_t out[32]);

/* Hex encoding */
void bytes_to_hex(const uint8_t *bytes, size_t len, char *hex_out);
int hex_to_bytes(const char *hex, uint8_t *out, size_t out_max);

/* Cryptographically secure random bytes and tokens */
int csprng_bytes(uint8_t *buf, size_t len);
int generate_random_token(char *out, size_t hex_len);

/* Password hashing using PBKDF2-HMAC-SHA256 (10,000 iterations) */
int hash_password(const char *password, char *out_buf, size_t out_size);
int verify_password(const char *password, const char *stored_hash);

/* Constant-time string/byte comparison */
int constant_time_eq(const char *a, const char *b, size_t len);

/* Simple URL-encoding helper for UPI strings */
void url_encode(const char *src, char *dst, size_t dst_size);

/* Safe string copy and slugify */
void safe_strcpy(char *dst, const char *src, size_t dst_size);
void slugify(const char *src, char *dst, size_t dst_size);

/* Ensure directory exists (recursive) */
int ensure_dir_exists(const char *path);

#endif /* CRYPTO_UTIL_H */
