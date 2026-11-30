#include "sb.h"
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/crypto.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>

static void be32(unsigned char *b, uint32_t n) {
    b[0] = (unsigned char)(n >> 24);
    b[1] = (unsigned char)(n >> 16);
    b[2] = (unsigned char)(n >> 8);
    b[3] = (unsigned char)n;
}
static uint32_t from32(const unsigned char *b) {
    return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
}
static int io_all(int fd, void *memory, size_t n, bool writing) {
    unsigned char *b = memory;
    while (n) {
        ssize_t r = writing ? write(fd, b, n) : read(fd, b, n);
        if (r <= 0)
            return -1;
        b += (size_t)r;
        n -= (size_t)r;
    }
    return 0;
}
int sb_crypt_file(const char *in, const char *out, const char *password, bool decrypt, sb_error *e) {
    if (strlen(password) < 8 || strlen(password) > 256)
        return sb_fail(e, "password_length", "Use 8–256 bytes");
    int src = open(in, O_RDONLY | O_NOFOLLOW);
    if (src < 0)
        return sb_fail(e, "read_failed", "Cannot open input");
    int dst = open(out, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (dst < 0) {
        close(src);
        return sb_fail(e, "write_failed", "Cannot create encrypted output");
    }
    unsigned char header[40] = {0}, key[32] = {0}, plain[SB_CHUNK], cipher[SB_CHUNK], tag[16];
    int result = -1;
    uint64_t total = 0;
    if (decrypt) {
        if (io_all(src, header, sizeof(header), false) || memcmp(header, "PS5SBK01", 8) ||
            from32(header + 32) != 600000 || from32(header + 36) != SB_CHUNK)
            goto done;
    } else {
        memcpy(header, "PS5SBK01", 8);
        if (RAND_bytes(header + 8, 24) != 1)
            goto done;
        be32(header + 32, 600000);
        be32(header + 36, SB_CHUNK);
        if (io_all(dst, header, sizeof(header), true))
            goto done;
    }
    if (PKCS5_PBKDF2_HMAC(password, (int)strlen(password), header + 8, 16, 600000, EVP_sha256(), 32, key) !=
        1)
        goto done;
    for (uint32_t index = 0; index < UINT32_MAX; index++) {
        unsigned char frame[9] = {0}, nonce[12], aad[49];
        size_t len = 0;
        bool final = false;
        if (decrypt) {
            if (io_all(src, frame, 9, false))
                goto done;
            len = from32(frame);
            final = frame[8] == 1;
            if (from32(frame + 4) != index || len > SB_CHUNK || frame[8] > 1 || (final && len) ||
                (!final && !len) || io_all(src, cipher, len, false) || io_all(src, tag, 16, false))
                goto done;
        } else {
            while (len < SB_CHUNK) {
                ssize_t n = read(src, plain + len, SB_CHUNK - len);
                if (n < 0)
                    goto done;
                if (!n)
                    break;
                len += (size_t)n;
            }
            final = len == 0;
            be32(frame, (uint32_t)len);
            be32(frame + 4, index);
            frame[8] = final ? 1 : 0;
        }
        total += len;
        if (total > SB_MAX_BYTES)
            goto done;
        memcpy(nonce, header + 24, 8);
        be32(nonce + 8, index);
        memcpy(aad, header, 40);
        memcpy(aad + 40, frame, 9);
        EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
        if (!ctx)
            goto done;
        int n = 0, last = 0, ok;
        if (decrypt) {
            ok = EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, key, nonce) == 1 &&
                 EVP_DecryptUpdate(ctx, NULL, &n, aad, 49) == 1 &&
                 EVP_DecryptUpdate(ctx, plain, &n, cipher, (int)len) == 1 &&
                 EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, 16, tag) == 1 &&
                 EVP_DecryptFinal_ex(ctx, plain + n, &last) == 1;
        } else {
            ok = EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, key, nonce) == 1 &&
                 EVP_EncryptUpdate(ctx, NULL, &n, aad, 49) == 1 &&
                 EVP_EncryptUpdate(ctx, cipher, &n, plain, (int)len) == 1 &&
                 EVP_EncryptFinal_ex(ctx, cipher + n, &last) == 1 &&
                 EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, 16, tag) == 1;
        }
        EVP_CIPHER_CTX_free(ctx);
        if (!ok)
            goto done;
        if (decrypt) {
            if (io_all(dst, plain, len, true))
                goto done;
        } else if (io_all(dst, frame, 9, true) || io_all(dst, cipher, len, true) ||
                   io_all(dst, tag, 16, true))
            goto done;
        if (final) {
            if (decrypt) {
                unsigned char extra;
                if (read(src, &extra, 1) != 0)
                    goto done;
            }
            result = fsync(dst);
            break;
        }
    }
done:
    OPENSSL_cleanse(key, sizeof(key));
    OPENSSL_cleanse(plain, sizeof(plain));
    close(src);
    if (close(dst))
        result = -1;
    if (result) {
        unlink(out);
        return sb_fail(e, "crypto_authentication",
                       "Encryption failed or wrong password, altered/truncated archive");
    }
    return 0;
}
