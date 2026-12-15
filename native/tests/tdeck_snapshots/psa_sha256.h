#pragma once

#include <CommonCrypto/CommonDigest.h>
#include <cstddef>
#include <cstdint>

using psa_status_t = int;
constexpr psa_status_t PSA_SUCCESS = 0;
constexpr psa_status_t PSA_ERROR_GENERIC_ERROR = -132;
constexpr unsigned PSA_ALG_SHA_256 = 1;

struct psa_hash_operation_t {
    CC_SHA256_CTX hash;
    bool started;
};
#define PSA_HASH_OPERATION_INIT {}

inline psa_status_t psa_crypto_init() { return PSA_SUCCESS; }

// This shim matches the subset of PSA's one-shot and streaming SHA-256 API used by snapshots.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
inline psa_status_t psa_hash_setup(psa_hash_operation_t *op, unsigned algorithm) {
    if (algorithm != PSA_ALG_SHA_256 || op->started) return PSA_ERROR_GENERIC_ERROR;
    op->started = CC_SHA256_Init(&op->hash) == 1;
    return op->started ? PSA_SUCCESS : PSA_ERROR_GENERIC_ERROR;
}

inline psa_status_t psa_hash_update(psa_hash_operation_t *op, const uint8_t *input, size_t size) {
    return op->started && size <= UINT32_MAX && CC_SHA256_Update(&op->hash, input, static_cast<CC_LONG>(size)) == 1
        ? PSA_SUCCESS : PSA_ERROR_GENERIC_ERROR;
}

inline psa_status_t psa_hash_finish(psa_hash_operation_t *op, uint8_t *out, size_t capacity, size_t *written) {
    *written = 0;
    if (!op->started || capacity < CC_SHA256_DIGEST_LENGTH || CC_SHA256_Final(out, &op->hash) != 1) {
        return PSA_ERROR_GENERIC_ERROR;
    }
    op->started = false;
    *written = CC_SHA256_DIGEST_LENGTH;
    return PSA_SUCCESS;
}
#pragma clang diagnostic pop

inline psa_status_t psa_hash_abort(psa_hash_operation_t *op) {
    *op = {};
    return PSA_SUCCESS;
}

inline psa_status_t psa_hash_compute(unsigned algorithm, const uint8_t *input, size_t size,
                                     uint8_t *out, size_t capacity, size_t *written) {
    psa_hash_operation_t op = PSA_HASH_OPERATION_INIT;
    if (psa_hash_setup(&op, algorithm) != PSA_SUCCESS || psa_hash_update(&op, input, size) != PSA_SUCCESS) {
        return PSA_ERROR_GENERIC_ERROR;
    }
    return psa_hash_finish(&op, out, capacity, written);
}
