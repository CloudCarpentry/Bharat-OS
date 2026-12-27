#include "crc.h"

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define CRC_VECTOR(text, expected)                                             \
  {(const uint8_t *)(text), sizeof(text) - 1u, (expected)}

typedef struct {
  const uint8_t *data;
  size_t length;
  uint32_t expected;
} crc_vector_t;

static const crc_vector_t test_vectors[] = {
    CRC_VECTOR("", 0x00000000u),
    CRC_VECTOR("123456789", 0xCBF43926u),
    CRC_VECTOR("a", 0xE8B7BE43u),
    CRC_VECTOR("abc", 0x352441C2u),
    CRC_VECTOR("abcdefgh", 0xAEEF2A50u),
    CRC_VECTOR("abcdefghijklmnop", 0x943AC093u),
};

/* Independent bit-by-bit IEEE 802.3 CRC-32 reference (polynomial 0xEDB88320). */
static uint32_t crc32_ref_bitwise(const uint8_t *data, size_t len) {
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < len; ++i) {
    crc ^= data[i];
    for (int b = 0; b < 8; ++b) {
      uint32_t mask = (uint32_t)-(int32_t)(crc & 1u);
      crc = (crc >> 1) ^ (0xEDB88320u & mask);
    }
  }
  return crc ^ 0xFFFFFFFFu;
}

static unsigned g_backend1_calls = 0u;
static unsigned g_backend2_calls = 0u;

static uint32_t mock_backend_1(const uint8_t *data, size_t len) {
  ++g_backend1_calls;
  return bharat_msg_crc32_generic(data, len);
}

static uint32_t mock_backend_2(const uint8_t *data, size_t len) {
  ++g_backend2_calls;
  return 0xDEAD0000u;
}

int main(void) {
  uint8_t buf[192];
  uint8_t zeros[64];
  uint8_t ones[64];

  memset(zeros, 0x00, sizeof(zeros));
  memset(ones, 0xFF, sizeof(ones));

  for (size_t i = 0; i < sizeof(test_vectors) / sizeof(test_vectors[0]); ++i) {
    assert(bharat_msg_crc32(test_vectors[i].data, test_vectors[i].length) ==
           test_vectors[i].expected);
    assert(bharat_msg_crc32_generic(test_vectors[i].data,
                                    test_vectors[i].length) ==
           test_vectors[i].expected);
    assert(crc32_ref_bitwise(test_vectors[i].data, test_vectors[i].length) ==
           test_vectors[i].expected);
  }

  /* Verify all-zero and all-0xFF buffers against bitwise reference */
  assert(bharat_msg_crc32(zeros, sizeof(zeros)) ==
         crc32_ref_bitwise(zeros, sizeof(zeros)));
  assert(bharat_msg_crc32(ones, sizeof(ones)) ==
         crc32_ref_bitwise(ones, sizeof(ones)));

  /* Unaligned offset (0..7) and length (0..128) sweep against bitwise reference */
  for (size_t i = 0; i < sizeof(buf); ++i) {
    buf[i] = (uint8_t)((i * 37u + 13u) & 0xFFu);
  }
  for (size_t offset = 0; offset < 8u; ++offset) {
    for (size_t length = 0; length <= 128u; ++length) {
      uint32_t expected = crc32_ref_bitwise(buf + offset, length);
      assert(bharat_msg_crc32(buf + offset, length) == expected);
      assert(bharat_msg_crc32_generic(buf + offset, length) == expected);
    }
  }

  /* NULL registration must leave default generic fallback intact */
  bharat_msg_crc_register_backend(NULL);
  assert(bharat_msg_crc32((const uint8_t *)"123456789", 9u) == 0xCBF43926u);

  /* One-shot backend registration: first non-NULL wins; second is ignored */
  bharat_msg_crc_register_backend(mock_backend_1);
  bharat_msg_crc_register_backend(mock_backend_2);
  assert(bharat_msg_crc32((const uint8_t *)"123456789", 9u) == 0xCBF43926u);
  assert(g_backend1_calls == 1u);
  assert(g_backend2_calls == 0u);

  printf("PASS: host_test_libmsg_crc\n");
  return 0;
}
