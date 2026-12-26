#include <bharat/libc/memops.h>
#include <errno.h>
#include <string.h>

#include "check.h"
#include "reference.h"

static uint64_t g_random = 0x0123456789ABCDEFU;

/* Every start and length around the size of a word, and nothing outside it is changed */
static void memory(void) {
    uint8_t from[96], to[96], expected[96];
    for (unsigned i = 0; i < 96U; ++i) from[i] = (uint8_t)(i + 1U);
    for (unsigned s = 0; s < 17U; ++s) {
        for (unsigned d = 0; d < 17U; ++d) {
            for (unsigned n = 0; n < 60U; ++n) {
                memset(to, 0xEE, sizeof(to));
                for (unsigned i = 0; i < 96U; ++i) {
                    expected[i] = i >= d && i < d + n ? from[s + i - d] : 0xEEU;
                }
                CHECK(memcpy(to + d, from + s, n) == to + d);
                for (unsigned i = 0; i < 96U; ++i) CHECK(to[i] == expected[i]);

                for (unsigned i = 0; i < 96U; ++i) to[i] = from[i];
                for (unsigned i = 0; i < 96U; ++i) {
                    expected[i] = i >= d && i < d + n ? from[s + i - d] : from[i];
                }
                CHECK(memmove(to + d, to + s, n) == to + d);
                for (unsigned i = 0; i < 96U; ++i) CHECK(to[i] == expected[i]);

                CHECK(memset(to + d, 0x1A5, n) == to + d);
                for (unsigned i = 0; i < 96U; ++i) {
                    CHECK(to[i] == (i >= d && i < d + n ? 0xA5U : expected[i]));
                }
            }
        }
    }
    CHECK(memcmp("abc", "abd", 3U) < 0 && memcmp("ab\xFF", "abc", 3U) > 0);
    CHECK(memcmp("abc", "abd", 2U) == 0 && memcmp("a", "b", 0U) == 0);
    CHECK(memchr(from, 5, 96U) == from + 4 && memchr(from, 5, 4U) == NULL);
}

static void random_text(char *text, unsigned most) {
    const unsigned length = (unsigned)(next_random(&g_random) % most);
    for (unsigned i = 0; i < length; ++i) text[i] = "ab\xE1"[next_random(&g_random) % 3U];
    text[length] = '\0';
}

static int sign(int value) { return (value > 0) - (value < 0); }

static void searching(void) {
    char a[16], b[6];
    for (unsigned i = 0; i < 50000U; ++i) {
        random_text(a, 16U);
        random_text(b, 6U);
        const size_t n = next_random(&g_random) % 8U;
        CHECK(strspn(a, b) == ref_strspn(a, b) && strcspn(a, b) == ref_strcspn(a, b));
        CHECK(strstr(a, b) == ref_strstr(a, b));
        CHECK(sign(strncmp(a, b, n)) == sign(ref_strncmp(a, b, n)));
        CHECK(sign(strcmp(a, b)) == sign(ref_strncmp(a, b, 99U)));
        const char *found = strpbrk(a, b);
        CHECK(a[ref_strcspn(a, b)] == '\0' ? found == NULL : found == a + ref_strcspn(a, b));
    }
    const char *text = "hello";
    CHECK(strchr(text, 'l') == text + 2 && strrchr(text, 'l') == text + 3);
    CHECK(strchr(text, '\0') == text + 5 && strrchr(text, '\0') == text + 5);
    CHECK(strchr(text, 'x') == NULL && strrchr(text, 'x') == NULL);
    CHECK(strlen("") == 0U && strnlen(text, 3U) == 3U && strnlen(text, 9U) == 5U);
}

static void copying(void) {
    char text[8];
    memset(text, 'x', sizeof(text));
    CHECK(strncpy(text, "ab", 5U) == text && memcmp(text, "ab\0\0\0xxx", 8U) == 0);
    CHECK(strncpy(text, "abcdef", 3U) == text && memcmp(text, "abc\0\0xxx", 8U) == 0);
    CHECK(strcpy(text, "ab") == text && strcat(text, "cd") == text && strcmp(text, "abcd") == 0);
    CHECK(strcmp(strncat(text, "efgh", 2U), "abcdef") == 0);
    CHECK(strlcpy(text, "0123456789", sizeof(text)) == 10U && strcmp(text, "0123456") == 0);
    CHECK(strlcpy(text, "abc", 0U) == 3U && text[0] == '0');
    CHECK(strlcpy(text, "abc", sizeof(text)) == 3U);
    CHECK(strlcat(text, "defghij", sizeof(text)) == 10U && strcmp(text, "abcdefg") == 0);
    CHECK(strlcat(text, "x", 3U) == 4U); /* text does not end within 3 */

    char list[] = ",a,,bc,";
    char *state = NULL;
    CHECK(strcmp(strtok_r(list, ",", &state), "a") == 0);
    CHECK(strcmp(strtok_r(NULL, ",", &state), "bc") == 0);
    CHECK(strtok_r(NULL, ",", &state) == NULL && strtok_r(NULL, ",", &state) == NULL);

    char *copy = strdup("copy");
    char *part = strndup("copy", 2U);
    CHECK(strcmp(copy, "copy") == 0 && strcmp(part, "co") == 0);
    free(copy);
    free(part);
    CHECK(strcmp(strerror(ENOMEM), "Cannot allocate memory") == 0);
    CHECK(strcmp(strerror(12345), "Unknown error") == 0);
}

int main(void) {
    memory();
    /* The same with what the kernel says about the CPU, which is accepted once */
    bharat_cpu_features_v1_t features = {.abi_version = BHARAT_CPU_FEATURES_ABI_V1,
        .size = sizeof(features), .feature_words = {1U << BHARAT_CPU_FEATURE_FAST_STRING}};
    CHECK(bh_libc_memops_init(&features) && !bh_libc_memops_init(&features));
    memory();
    searching();
    copying();
    return 0;
}
