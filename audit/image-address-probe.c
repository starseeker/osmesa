/* Public-domain POSIX diagnostic; reserves address space without touching it. */
#include <stdio.h>
#include <stdint.h>
#include <sys/mman.h>
#include "main/mtypes.h"
#include "main/image.h"
int
main(void)
{
    struct gl_pixelstore_attrib packing = {0};
    size_t stride;
    void *image, *p;
    int failed = 0;

    if (sizeof(void *) < 8) {
        puts("image address diagnostic requires a 64-bit host");
        return 0;
    }
    stride = (size_t) UINT64_C(4294967296);
    image = mmap(NULL, stride + 4096, PROT_NONE, MAP_PRIVATE|MAP_ANON, -1, 0);
    if (image == MAP_FAILED) return 2;
    packing.Alignment = 4;
    packing.RowLength = 1 << 30;
    packing.SkipRows = 1;
    p = _mesa_image_address(2, &packing, image, 1, 1, GL_RGBA,
                            GL_UNSIGNED_BYTE, 0, 0, 0);
    printf("RGBA row offset %llu expected %llu\n",
           (unsigned long long) ((uintptr_t) p - (uintptr_t) image),
           (unsigned long long) stride);
    failed |= (uintptr_t) p - (uintptr_t) image != stride;

    packing.SkipRows = 0;
    packing.SkipImages = 1;
    packing.ImageHeight = 32;
    p = _mesa_image_address(3, &packing, image, 1, 1, GL_COLOR_INDEX,
                            GL_BITMAP, 0, 0, 0);
    printf("bitmap image offset %llu expected %llu\n",
           (unsigned long long) ((uintptr_t) p - (uintptr_t) image),
           (unsigned long long) stride);
    failed |= (uintptr_t) p - (uintptr_t) image != stride;
    munmap(image, stride + 4096);
    return failed;
}
