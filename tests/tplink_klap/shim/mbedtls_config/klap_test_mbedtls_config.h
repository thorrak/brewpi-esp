/* The parts of mbedTLS that the KLAP transport uses - and nothing else, so that the handful of
 * mbedTLS sources the test compiles are enough to link against. */
#define MBEDTLS_MD_C
#define MBEDTLS_MD5_C
#define MBEDTLS_SHA1_C
#define MBEDTLS_SHA224_C
#define MBEDTLS_SHA256_C
#define MBEDTLS_AES_C
#define MBEDTLS_CIPHER_MODE_CBC
#define MBEDTLS_BASE64_C
