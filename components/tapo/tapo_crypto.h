#pragma once

#include <mbedtls/version.h>

// Mbed TLS 4 (ESP-IDF 6+) removed the legacy mbedtls_aes_* / mbedtls_ctr_drbg_*
// APIs; PSA Crypto replaces them. Older versions keep using the legacy API.
// Host tests can force the PSA code path with -DTAPO_USE_PSA.
#if !defined(TAPO_USE_PSA) && MBEDTLS_VERSION_NUMBER >= 0x04000000
#define TAPO_USE_PSA
#endif
