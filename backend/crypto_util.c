#include "crypto_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>

#ifdef _WIN32
#include <windows.h>
#include <wincrypt.h>
#include <direct.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#include <fcntl.h>
#include <unistd.h>
#endif

/* =========================================================================
 * SHA-256 Implementation (FIPS 180-4)
 * ========================================================================= */
#define ROTR32(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static const uint32_t K256[64] = {
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U,
    0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
    0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U,
    0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
    0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU,
    0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
    0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U,
    0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
    0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U,
    0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
    0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U,
    0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
    0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U,
    0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U,
    0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U
};

typedef struct {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t buf[64];
    size_t buf_len;
} sha256_ctx;

static void sha256_transform(sha256_ctx *ctx, const uint8_t block[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)block[i * 4] << 24) |
               ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8) |
               ((uint32_t)block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ROTR32(w[i - 15], 7) ^ ROTR32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ROTR32(w[i - 2], 17) ^ ROTR32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = ctx->state[0], b = ctx->state[1], c = ctx->state[2], d = ctx->state[3];
    uint32_t e = ctx->state[4], f = ctx->state[5], g = ctx->state[6], h = ctx->state[7];

    for (int i = 0; i < 64; i++) {
        uint32_t S1 = ROTR32(e, 6) ^ ROTR32(e, 11) ^ ROTR32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t temp1 = h + S1 + ch + K256[i] + w[i];
        uint32_t S0 = ROTR32(a, 2) ^ ROTR32(a, 13) ^ ROTR32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = S0 + maj;

        h = g; g = f; f = e; e = d + temp1;
        d = c; c = b; b = a; a = temp1 + temp2;
    }

    ctx->state[0] += a; ctx->state[1] += b; ctx->state[2] += c; ctx->state[3] += d;
    ctx->state[4] += e; ctx->state[5] += f; ctx->state[6] += g; ctx->state[7] += h;
}

static void sha256_init(sha256_ctx *ctx) {
    ctx->state[0] = 0x6a09e667U; ctx->state[1] = 0xbb67ae85U;
    ctx->state[2] = 0x3c6ef372U; ctx->state[3] = 0xa54ff53aU;
    ctx->state[4] = 0x510e527fU; ctx->state[5] = 0x9b05688cU;
    ctx->state[6] = 0x1f83d9abU; ctx->state[7] = 0x5be0cd19U;
    ctx->bitlen = 0;
    ctx->buf_len = 0;
}

static void sha256_update(sha256_ctx *ctx, const uint8_t *data, size_t len) {
    for (size_t i = 0; i < len; i++) {
        ctx->buf[ctx->buf_len++] = data[i];
        if (ctx->buf_len == 64) {
            sha256_transform(ctx, ctx->buf);
            ctx->bitlen += 512;
            ctx->buf_len = 0;
        }
    }
}

static void sha256_final(sha256_ctx *ctx, uint8_t hash[32]) {
    size_t i = ctx->buf_len;
    if (ctx->buf_len < 56) {
        ctx->buf[i++] = 0x80;
        while (i < 56) ctx->buf[i++] = 0x00;
    } else {
        ctx->buf[i++] = 0x80;
        while (i < 64) ctx->buf[i++] = 0x00;
        sha256_transform(ctx, ctx->buf);
        memset(ctx->buf, 0, 56);
    }
    ctx->bitlen += ctx->buf_len * 8ULL;
    for (int j = 0; j < 8; j++) {
        ctx->buf[63 - j] = (uint8_t)((ctx->bitlen >> (j * 8)) & 0xff);
    }
    sha256_transform(ctx, ctx->buf);

    for (int j = 0; j < 8; j++) {
        hash[j * 4]     = (uint8_t)((ctx->state[j] >> 24) & 0xff);
        hash[j * 4 + 1] = (uint8_t)((ctx->state[j] >> 16) & 0xff);
        hash[j * 4 + 2] = (uint8_t)((ctx->state[j] >> 8) & 0xff);
        hash[j * 4 + 3] = (uint8_t)(ctx->state[j] & 0xff);
    }
}

void sha256_hash(const uint8_t *data, size_t len, uint8_t out[32]) {
    sha256_ctx ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, data, len);
    sha256_final(&ctx, out);
}

void hmac_sha256(const uint8_t *key, size_t key_len,
                 const uint8_t *data, size_t data_len,
                 uint8_t out[32]) {
    uint8_t k_pad[64];
    uint8_t tk[32];
    if (key_len > 64) {
        sha256_hash(key, key_len, tk);
        key = tk;
        key_len = 32;
    }
    memset(k_pad, 0, sizeof(k_pad));
    memcpy(k_pad, key, key_len);

    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; i++) {
        ipad[i] = k_pad[i] ^ 0x36;
        opad[i] = k_pad[i] ^ 0x5c;
    }

    uint8_t inner_hash[32];
    sha256_ctx ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, ipad, 64);
    sha256_update(&ctx, data, data_len);
    sha256_final(&ctx, inner_hash);

    sha256_init(&ctx);
    sha256_update(&ctx, opad, 64);
    sha256_update(&ctx, inner_hash, 32);
    sha256_final(&ctx, out);
}

void bytes_to_hex(const uint8_t *bytes, size_t len, char *hex_out) {
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < len; i++) {
        hex_out[i * 2]     = hex[(bytes[i] >> 4) & 0x0f];
        hex_out[i * 2 + 1] = hex[bytes[i] & 0x0f];
    }
    hex_out[len * 2] = '\0';
}

int hex_to_bytes(const char *hex, uint8_t *out, size_t out_max) {
    size_t len = strlen(hex);
    if (len % 2 != 0 || len / 2 > out_max) return -1;
    for (size_t i = 0; i < len / 2; i++) {
        unsigned int v = 0;
        if (sscanf(hex + i * 2, "%2x", &v) != 1) return -1;
        out[i] = (uint8_t)v;
    }
    return (int)(len / 2);
}

int csprng_bytes(uint8_t *buf, size_t len) {
#ifdef _WIN32
    HCRYPTPROV hProv = 0;
    if (!CryptAcquireContextA(&hProv, NULL, NULL, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT)) {
        return -1;
    }
    BOOL ok = CryptGenRandom(hProv, (DWORD)len, buf);
    CryptReleaseContext(hProv, 0);
    return ok ? 0 : -1;
#else
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0) return -1;
    size_t total = 0;
    while (total < len) {
        ssize_t n = read(fd, buf + total, len - total);
        if (n <= 0) { close(fd); return -1; }
        total += (size_t)n;
    }
    close(fd);
    return 0;
#endif
}

int generate_random_token(char *out, size_t hex_len) {
    size_t byte_len = hex_len / 2;
    if (byte_len == 0 || byte_len > 64) return -1;
    uint8_t buf[64];
    if (csprng_bytes(buf, byte_len) != 0) return -1;
    bytes_to_hex(buf, byte_len, out);
    return 0;
}

static void pbkdf2_hmac_sha256(const char *password, const uint8_t *salt, size_t salt_len,
                               int iterations, uint8_t out[32]) {
    uint8_t u[32], t[32];
    uint8_t salt_block[68];
    if (salt_len > 64) salt_len = 64;
    memcpy(salt_block, salt, salt_len);
    salt_block[salt_len]     = 0;
    salt_block[salt_len + 1] = 0;
    salt_block[salt_len + 2] = 0;
    salt_block[salt_len + 3] = 1;

    size_t pw_len = strlen(password);
    hmac_sha256((const uint8_t *)password, pw_len, salt_block, salt_len + 4, u);
    memcpy(t, u, 32);

    for (int iter = 1; iter < iterations; iter++) {
        hmac_sha256((const uint8_t *)password, pw_len, u, 32, u);
        for (int j = 0; j < 32; j++) {
            t[j] ^= u[j];
        }
    }
    memcpy(out, t, 32);
}

int hash_password(const char *password, char *out_buf, size_t out_size) {
    if (!password || strlen(password) == 0 || out_size < 120) return -1;
    uint8_t salt[16];
    if (csprng_bytes(salt, sizeof(salt)) != 0) return -1;

    uint8_t dk[32];
    pbkdf2_hmac_sha256(password, salt, sizeof(salt), 10000, dk);

    char salt_hex[33], dk_hex[65];
    bytes_to_hex(salt, sizeof(salt), salt_hex);
    bytes_to_hex(dk, sizeof(dk), dk_hex);

    snprintf(out_buf, out_size, "pbkdf2_sha256$10000$%s$%s", salt_hex, dk_hex);
    return 0;
}

int constant_time_eq(const char *a, const char *b, size_t len) {
    unsigned char diff = 0;
    for (size_t i = 0; i < len; i++) {
        diff |= (unsigned char)(a[i] ^ b[i]);
    }
    return diff == 0;
}

int verify_password(const char *password, const char *stored_hash) {
    if (!password || !stored_hash) return 0;
    char copy[256];
    safe_strcpy(copy, stored_hash, sizeof(copy));

    char *p1 = strchr(copy, '$');
    if (!p1) return 0;
    *p1++ = '\0';
    if (strcmp(copy, "pbkdf2_sha256") != 0) return 0;

    char *p2 = strchr(p1, '$');
    if (!p2) return 0;
    *p2++ = '\0';
    int iters = atoi(p1);
    if (iters < 1000 || iters > 500000) return 0;

    char *p3 = strchr(p2, '$');
    if (!p3) return 0;
    *p3++ = '\0';

    uint8_t salt[32];
    int salt_len = hex_to_bytes(p2, salt, sizeof(salt));
    if (salt_len <= 0) return 0;

    uint8_t dk[32];
    pbkdf2_hmac_sha256(password, salt, (size_t)salt_len, iters, dk);
    char dk_hex[65];
    bytes_to_hex(dk, 32, dk_hex);

    if (strlen(p3) != 64) return 0;
    return constant_time_eq(dk_hex, p3, 64);
}

void url_encode(const char *src, char *dst, size_t dst_size) {
    static const char hex[] = "0123456789ABCDEF";
    size_t pos = 0;
    if (!src || !dst || dst_size == 0) return;
    while (*src && pos + 4 < dst_size) {
        unsigned char c = (unsigned char)*src;
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            dst[pos++] = (char)c;
        } else {
            dst[pos++] = '%';
            dst[pos++] = hex[(c >> 4) & 0x0f];
            dst[pos++] = hex[c & 0x0f];
        }
        src++;
    }
    dst[pos] = '\0';
}

void safe_strcpy(char *dst, const char *src, size_t dst_size) {
    if (!dst || dst_size == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t len = strlen(src);
    if (len >= dst_size) len = dst_size - 1;
    memcpy(dst, src, len);
    dst[len] = '\0';
}

void slugify(const char *src, char *dst, size_t dst_size) {
    size_t pos = 0;
    int prev_dash = 1;
    if (!dst || dst_size == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    while (*src && pos + 1 < dst_size) {
        unsigned char c = (unsigned char)*src;
        if (isalnum(c)) {
            dst[pos++] = (char)tolower(c);
            prev_dash = 0;
        } else if (!prev_dash) {
            dst[pos++] = '-';
            prev_dash = 1;
        }
        src++;
    }
    if (pos > 0 && dst[pos - 1] == '-') pos--;
    dst[pos] = '\0';
}

int ensure_dir_exists(const char *path) {
    if (!path || !*path) return -1;
    char tmp[512];
    safe_strcpy(tmp, path, sizeof(tmp));
    size_t len = strlen(tmp);
    if (len > 0 && (tmp[len - 1] == '/' || tmp[len - 1] == '\\')) {
        tmp[len - 1] = '\0';
    }
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/' || *p == '\\') {
#ifdef _WIN32
            /* skip drive letter like C: */
            if (p - tmp == 2 && tmp[1] == ':') continue;
            char orig = *p;
            *p = '\0';
            _mkdir(tmp);
            *p = orig;
#else
            char orig = *p;
            *p = '\0';
            mkdir(tmp, 0755);
            *p = orig;
#endif
        }
    }
#ifdef _WIN32
    _mkdir(tmp);
#else
    mkdir(tmp, 0755);
#endif
    return 0;
}
