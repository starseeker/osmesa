/* Public-domain tests of the actual pixel-store arithmetic, without images. */
#include <stdio.h>
#include <stdint.h>
#include <limits.h>
#include "main/image.h"

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); return 1; \
} } while (0)

int main(void)
{
    struct gl_pixelstore_attrib pack = {0};
    GLintptr offset, lo, hi;
    pack.Alignment = 4;
    CHECK(_mesa_image_row_stride(&pack, 5, GL_RGB, GL_UNSIGNED_BYTE) == 16);
    pack.Invert = GL_TRUE;
    CHECK(_mesa_image_row_stride(&pack, 5, GL_RGB, GL_UNSIGNED_BYTE) == -16);
    pack.Alignment = 8;
    pack.RowLength = 7;
    pack.ImageHeight = 5;
    pack.SkipImages = 2;
    pack.SkipRows = 1;
    pack.SkipPixels = 2;
    pack.Invert = GL_FALSE;
    CHECK(_mesa_image_image_stride(&pack, 3, 4, GL_RGBA, GL_UNSIGNED_BYTE) == 160);
    CHECK(_mesa_image_offset(3, &pack, 3, 4, GL_RGBA, GL_UNSIGNED_BYTE,
                             1, 2, 3, &offset) && offset == 596);
    pack.Invert = GL_TRUE;
    CHECK(_mesa_image_offset(3, &pack, 3, 4, GL_RGBA, GL_UNSIGNED_BYTE,
                             1, 2, 3, &offset) && offset == 500);
    CHECK(_mesa_image_access_bounds(3, &pack, 3, 4, 2, GL_RGBA,
                                    GL_UNSIGNED_BYTE, &lo, &hi));
    CHECK(lo == 296 && hi == 564);
    pack.SkipImages = pack.SkipRows = 0;
    pack.SkipPixels = 7;
    pack.Alignment = 1;
    pack.RowLength = 0;
    CHECK(_mesa_image_access_bounds(2, &pack, 2, 1, 1, GL_COLOR_INDEX,
                                    GL_BITMAP, &lo, &hi));
    CHECK(lo == 0 && hi == 2); /* Two pixels crossing a byte boundary. */
    pack.RowLength = 9;
    pack.SkipPixels = 0;
    CHECK(_mesa_image_row_stride(&pack, 1, GL_COLOR_INDEX, GL_BITMAP) == -2);
    CHECK(_mesa_image_offset(2, &pack, 1, 2, GL_COLOR_INDEX, GL_BITMAP,
                             0, 0, 0, &offset) && offset == 2);
    CHECK(_mesa_image_offset(2, &pack, 1, 2, GL_COLOR_INDEX, GL_BITMAP,
                             0, 1, 0, &offset) && offset == 0);

    pack.SkipPixels = 0;
    pack.Invert = GL_FALSE;
    CHECK(!_mesa_valid_image_address(2, &pack, 1, 1, 1, GL_RGBA,
                                     GL_UNSIGNED_BYTE,
                                     (void *) (UINTPTR_MAX - 1)));
    pack.RowLength = INT_MAX;
    pack.ImageHeight = INT_MAX;
    CHECK(!_mesa_image_offset(3, &pack, 1, 1, GL_RGBA, GL_FLOAT,
                              INT_MAX, 0, 0, &offset));
    CHECK(!_mesa_image_access_bounds(3, &pack, 1, 1, INT_MAX, GL_RGBA,
                                     GL_FLOAT, &lo, &hi));
    if (sizeof(GLintptr) > 4) {
        pack.RowLength = 1 << 30;
        CHECK(_mesa_image_row_stride(&pack, 1, GL_RGBA, GL_UNSIGNED_BYTE)
              == (GLintptr) UINT64_C(4294967296));
        pack.Invert = GL_TRUE;
        CHECK(_mesa_image_row_stride(&pack, 1, GL_RGBA, GL_UNSIGNED_BYTE)
              == -(GLintptr) UINT64_C(4294967296));
    }
    pack.Alignment = 3;
    CHECK(_mesa_image_row_stride(&pack, 1, GL_RGBA, GL_UNSIGNED_BYTE) == -1);
    puts("checked pixel-store layout passed");
    return 0;
}
