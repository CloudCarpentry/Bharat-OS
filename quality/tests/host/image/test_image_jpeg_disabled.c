/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdio.h>
#include "image.h"

#if BH_IMAGE_ENABLE_JPEG
#error "JPEG decoder must be compiled out for this test"
#endif

int main(void) {
    const unsigned char jpg[] = {0xFF, 0xD8, 0xFF, 0xC0, 0x00, 0x0B, 0x08,
                                 0x00, 0x01, 0x00, 0x01, 0x01, 0x01, 0x11, 0x00,
                                 0xFF, 0xD9};
    unsigned char out[16];
    bh_image_desc_t desc;
    assert(bh_image_identify(jpg, sizeof(jpg), &desc) == BH_IMAGE_ERR_UNSUPPORTED_FORMAT);
    assert(bh_image_decode(jpg, sizeof(jpg), BH_IMAGE_FMT_RGB888, out,
                           sizeof(out), &desc) == BH_IMAGE_ERR_UNSUPPORTED_FORMAT);
    printf("JPEG-disabled build test passed\n");
    return 0;
}
