#include <bharat/libc/build_info.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(void) {
    const bh_libc_build_info_t *info = bh_libc_get_build_info();
    printf("Consumer successfully running on BharatLibC version: %s\n", info->version);

    char *text = strdup("Relocation success!");
    if (text == NULL) return EXIT_FAILURE;
    puts(text);
    free(text);
    return EXIT_SUCCESS;
}
