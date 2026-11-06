/*
 * Mesa 3-D graphics library
 * Version:  7.0.1
 *
 * Copyright (C) 1999-2007  Brian Paul   All Rights Reserved.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included
 * in all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
 * OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * BRIAN PAUL BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN
 * AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
 * CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 */

/* Pixel format sizes and checked pixel-store address arithmetic. */
#include "glheader.h"
#include "image.h"

/**
 * Get the size of a GL data type.
 *
 * \param type GL data type.
 *
 * \return the size, in bytes, of the given data type, 0 if a GL_BITMAP, or -1
 * if an invalid type enum.
 */
GLint
_mesa_sizeof_type(GLenum type)
{
    switch (type) {
	case GL_BITMAP:
	    return 0;
	case GL_UNSIGNED_BYTE:
	    return sizeof(GLubyte);
	case GL_BYTE:
	    return sizeof(GLbyte);
	case GL_UNSIGNED_SHORT:
	    return sizeof(GLushort);
	case GL_SHORT:
	    return sizeof(GLshort);
	case GL_UNSIGNED_INT:
	    return sizeof(GLuint);
	case GL_INT:
	    return sizeof(GLint);
	case GL_FLOAT:
	    return sizeof(GLfloat);
	case GL_HALF_FLOAT_ARB:
	    return sizeof(GLhalfARB);
	default:
	    return -1;
    }
}


/**
 * Same as _mesa_sizeof_type() but also accepting the packed pixel
 * format data types.
 */
GLint
_mesa_sizeof_packed_type(GLenum type)
{
    switch (type) {
	case GL_BITMAP:
	    return 0;
	case GL_UNSIGNED_BYTE:
	    return sizeof(GLubyte);
	case GL_BYTE:
	    return sizeof(GLbyte);
	case GL_UNSIGNED_SHORT:
	    return sizeof(GLushort);
	case GL_SHORT:
	    return sizeof(GLshort);
	case GL_UNSIGNED_INT:
	    return sizeof(GLuint);
	case GL_INT:
	    return sizeof(GLint);
	case GL_HALF_FLOAT_ARB:
	    return sizeof(GLhalfARB);
	case GL_FLOAT:
	    return sizeof(GLfloat);
	case GL_UNSIGNED_BYTE_3_3_2:
	    return sizeof(GLubyte);
	case GL_UNSIGNED_BYTE_2_3_3_REV:
	    return sizeof(GLubyte);
	case GL_UNSIGNED_SHORT_5_6_5:
	    return sizeof(GLushort);
	case GL_UNSIGNED_SHORT_5_6_5_REV:
	    return sizeof(GLushort);
	case GL_UNSIGNED_SHORT_4_4_4_4:
	    return sizeof(GLushort);
	case GL_UNSIGNED_SHORT_4_4_4_4_REV:
	    return sizeof(GLushort);
	case GL_UNSIGNED_SHORT_5_5_5_1:
	    return sizeof(GLushort);
	case GL_UNSIGNED_SHORT_1_5_5_5_REV:
	    return sizeof(GLushort);
	case GL_UNSIGNED_INT_8_8_8_8:
	    return sizeof(GLuint);
	case GL_UNSIGNED_INT_8_8_8_8_REV:
	    return sizeof(GLuint);
	case GL_UNSIGNED_INT_10_10_10_2:
	    return sizeof(GLuint);
	case GL_UNSIGNED_INT_2_10_10_10_REV:
	    return sizeof(GLuint);
	case GL_UNSIGNED_SHORT_8_8_MESA:
	case GL_UNSIGNED_SHORT_8_8_REV_MESA:
	    return sizeof(GLushort);
	case GL_UNSIGNED_INT_24_8_EXT:
	    return sizeof(GLuint);
	default:
	    return -1;
    }
}


/**
 * Get the number of components in a pixel format.
 *
 * \param format pixel format.
 *
 * \return the number of components in the given format, or -1 if a bad format.
 */
GLint
_mesa_components_in_format(GLenum format)
{
    switch (format) {
	case GL_COLOR_INDEX:
	case GL_COLOR_INDEX1_EXT:
	case GL_COLOR_INDEX2_EXT:
	case GL_COLOR_INDEX4_EXT:
	case GL_COLOR_INDEX8_EXT:
	case GL_COLOR_INDEX12_EXT:
	case GL_COLOR_INDEX16_EXT:
	case GL_STENCIL_INDEX:
	case GL_DEPTH_COMPONENT:
	case GL_RED:
	case GL_GREEN:
	case GL_BLUE:
	case GL_ALPHA:
	case GL_LUMINANCE:
	case GL_INTENSITY:
	    return 1;
	case GL_LUMINANCE_ALPHA:
	    return 2;
	case GL_RGB:
	    return 3;
	case GL_RGBA:
	    return 4;
	case GL_BGR:
	    return 3;
	case GL_BGRA:
	    return 4;
	case GL_ABGR_EXT:
	    return 4;
	case GL_YCBCR_MESA:
	    return 2;
	case GL_DEPTH_STENCIL_EXT:
	    return 2;
	default:
	    return -1;
    }
}


/**
 * Get the bytes per pixel of pixel format type pair.
 *
 * \param format pixel format.
 * \param type pixel type.
 *
 * \return bytes per pixel, or -1 if a bad format or type was given.
 */
GLint
_mesa_bytes_per_pixel(GLenum format, GLenum type)
{
    GLint comps = _mesa_components_in_format(format);
    if (comps < 0)
	return -1;

    switch (type) {
	case GL_BITMAP:
	    return 0;  /* special case */
	case GL_BYTE:
	case GL_UNSIGNED_BYTE:
	    return comps * sizeof(GLubyte);
	case GL_SHORT:
	case GL_UNSIGNED_SHORT:
	    return comps * sizeof(GLshort);
	case GL_INT:
	case GL_UNSIGNED_INT:
	    return comps * sizeof(GLint);
	case GL_FLOAT:
	    return comps * sizeof(GLfloat);
	case GL_HALF_FLOAT_ARB:
	    return comps * sizeof(GLhalfARB);
	case GL_UNSIGNED_BYTE_3_3_2:
	case GL_UNSIGNED_BYTE_2_3_3_REV:
	    if (format == GL_RGB || format == GL_BGR)
		return sizeof(GLubyte);
	    else
		return -1;  /* error */
	case GL_UNSIGNED_SHORT_5_6_5:
	case GL_UNSIGNED_SHORT_5_6_5_REV:
	    if (format == GL_RGB || format == GL_BGR)
		return sizeof(GLushort);
	    else
		return -1;  /* error */
	case GL_UNSIGNED_SHORT_4_4_4_4:
	case GL_UNSIGNED_SHORT_4_4_4_4_REV:
	case GL_UNSIGNED_SHORT_5_5_5_1:
	case GL_UNSIGNED_SHORT_1_5_5_5_REV:
	    if (format == GL_RGBA || format == GL_BGRA || format == GL_ABGR_EXT)
		return sizeof(GLushort);
	    else
		return -1;
	case GL_UNSIGNED_INT_8_8_8_8:
	case GL_UNSIGNED_INT_8_8_8_8_REV:
	case GL_UNSIGNED_INT_10_10_10_2:
	case GL_UNSIGNED_INT_2_10_10_10_REV:
	    if (format == GL_RGBA || format == GL_BGRA || format == GL_ABGR_EXT)
		return sizeof(GLuint);
	    else
		return -1;
	case GL_UNSIGNED_SHORT_8_8_MESA:
	case GL_UNSIGNED_SHORT_8_8_REV_MESA:
	    if (format == GL_YCBCR_MESA)
		return sizeof(GLushort);
	    else
		return -1;
	case GL_UNSIGNED_INT_24_8_EXT:
	    if (format == GL_DEPTH_STENCIL_EXT)
		return sizeof(GLuint);
	    else
		return -1;
	default:
	    return -1;
    }
}



/* All arithmetic is signed pointer-width arithmetic. Negative row strides
 * are valid (MESA_pack_invert), so overflow is reported separately. */
static GLboolean
add_offset(GLintptr a, GLintptr b, GLintptr *out)
{
    if ((b > 0 && a > INTPTR_MAX - b) ||
        (b < 0 && a < INTPTR_MIN - b))
        return GL_FALSE;
    *out = a + b;
    return GL_TRUE;
}

static GLboolean
subtract_offset(GLintptr a, GLintptr b, GLintptr *out)
{
    if ((b > 0 && a < INTPTR_MIN + b) ||
        (b < 0 && a > INTPTR_MAX + b))
        return GL_FALSE;
    *out = a - b;
    return GL_TRUE;
}

static GLboolean
scale_offset(GLintptr count, GLintptr stride, GLintptr *out)
{
    assert(stride >= 0);
    if (stride && (count > INTPTR_MAX / stride ||
                   count < INTPTR_MIN / stride))
        return GL_FALSE;
    *out = count * stride;
    return GL_TRUE;
}

static GLboolean
row_stride(const struct gl_pixelstore_attrib *packing, GLint width,
           GLenum format, GLenum type, GLintptr *stride)
{
    GLintptr bytes, pixels = packing->RowLength ? packing->RowLength : width;
    GLint components = _mesa_components_in_format(format);
    GLint bpp = _mesa_bytes_per_pixel(format, type);
    GLint alignment = packing->Alignment;
    if (pixels < 0 || components < 0 || bpp < 0 ||
        (alignment != 1 && alignment != 2 && alignment != 4 && alignment != 8))
        return GL_FALSE;
    if (type == GL_BITMAP) {
        if (!scale_offset(pixels, components, &bytes))
            return GL_FALSE;
        bytes = bytes / 8 + (bytes % 8 != 0);
    } else if (!scale_offset(pixels, bpp, &bytes)) {
        return GL_FALSE;
    }
    if (!add_offset(bytes, (alignment - bytes % alignment) % alignment,
                    stride))
        return GL_FALSE;
    return GL_TRUE;
}

GLintptr
_mesa_image_row_stride(const struct gl_pixelstore_attrib *packing,
                       GLint width, GLenum format, GLenum type)
{
    GLintptr stride;
    if (!row_stride(packing, width, format, type, &stride))
        return -1;
    return packing->Invert && type != GL_BITMAP ? -stride : stride;
}

GLintptr
_mesa_image_image_stride(const struct gl_pixelstore_attrib *packing,
                         GLint width, GLint height, GLenum format, GLenum type)
{
    GLintptr row, image;
    GLint rows = packing->ImageHeight ? packing->ImageHeight : height;
    if (rows < 0 || !row_stride(packing, width, format, type, &row) ||
        !scale_offset(rows, row, &image))
        return -1;
    return image;
}

/* Compute an offset without constructing a pointer. In particular, PBO
 * validation must distinguish offset zero from a failed calculation. */
GLboolean
_mesa_image_offset(GLuint dimensions,
                   const struct gl_pixelstore_attrib *packing,
                   GLsizei width, GLsizei height, GLenum format, GLenum type,
                   GLint img, GLint row, GLint column, GLintptr *offset)
{
    GLintptr rowBytes, imageBytes, rows, pixels, images, part, result = 0;
    GLint bpp = _mesa_bytes_per_pixel(format, type);
    if (dimensions < 1 || dimensions > 3 || width < 0 || height < 0 ||
        packing->SkipRows < 0 || packing->SkipPixels < 0 ||
        packing->SkipImages < 0 || packing->ImageHeight < 0 ||
        !row_stride(packing, width, format, type, &rowBytes) ||
        !add_offset(packing->SkipRows, row, &rows) ||
        !add_offset(packing->SkipPixels, column, &pixels))
        return GL_FALSE;
    if (dimensions == 3) {
        GLint imageRows = packing->ImageHeight ? packing->ImageHeight : height;
        if (!scale_offset(imageRows, rowBytes, &imageBytes) ||
            !add_offset(packing->SkipImages, img, &images) ||
            !scale_offset(images, imageBytes, &result))
            return GL_FALSE;
    }
    if (packing->Invert && type != GL_BITMAP) {
        if (!subtract_offset((GLintptr) height - 1, rows, &rows))
            return GL_FALSE;
    }
    if (!scale_offset(rows, rowBytes, &part) ||
        !add_offset(result, part, &result))
        return GL_FALSE;
    if (type == GL_BITMAP)
        part = pixels / 8;
    else if (!scale_offset(pixels, bpp, &part))
        return GL_FALSE;
    return add_offset(result, part, offset);
}

/* Bounds of bytes touched, with an exclusive upper bound. Evaluating the
 * extrema explicitly also covers inverted rows and overlapping images. */
GLboolean
_mesa_image_access_bounds(GLuint dimensions,
                          const struct gl_pixelstore_attrib *packing,
                          GLsizei width, GLsizei height, GLsizei depth,
                          GLenum format, GLenum type,
                          GLintptr *minimum, GLintptr *maximum)
{
    GLintptr first, last;
    GLint lowRow, highRow, bytes = _mesa_bytes_per_pixel(format, type);
    if (width < 0 || height < 0 || depth < 0 || bytes < 0)
        return GL_FALSE;
    if (!width || !height || !depth) {
        *minimum = *maximum = 0;
        return GL_TRUE;
    }
    lowRow = packing->Invert && type != GL_BITMAP ? height - 1 : 0;
    highRow = height - 1 - lowRow;
    if (!_mesa_image_offset(dimensions, packing, width, height, format, type,
                            0, lowRow, 0, &first) ||
        !_mesa_image_offset(dimensions, packing, width, height, format, type,
                            dimensions == 3 ? depth - 1 : 0,
                            highRow, width - 1, &last) ||
        !add_offset(last, type == GL_BITMAP ? 1 : bytes, &last))
        return GL_FALSE;
    *minimum = first;
    *maximum = last;
    return GL_TRUE;
}

GLboolean
_mesa_valid_image_address(GLuint dimensions,
                          const struct gl_pixelstore_attrib *packing,
                          GLsizei width, GLsizei height, GLsizei depth,
                          GLenum format, GLenum type, const GLvoid *image)
{
    GLintptr lo, hi;
    uintptr_t base = (uintptr_t) image;
    if (!_mesa_image_access_bounds(dimensions, packing, width, height, depth,
                                   format, type, &lo, &hi))
        return GL_FALSE;
    return (lo >= 0 || (uintptr_t) (-(lo + 1)) + 1 <= base) &&
           (hi < 0 || (uintptr_t) hi <= UINTPTR_MAX - base);
}

GLvoid *
_mesa_image_address(GLuint dimensions,
                    const struct gl_pixelstore_attrib *packing,
                    const GLvoid *image, GLsizei width, GLsizei height,
                    GLenum format, GLenum type,
                    GLint img, GLint row, GLint column)
{
    GLintptr offset;
    uintptr_t base = (uintptr_t) image;
    if (!_mesa_image_offset(dimensions, packing, width, height, format, type,
                            img, row, column, &offset) ||
        (offset >= 0 && (uintptr_t) offset > UINTPTR_MAX - base) ||
        (offset < 0 && (uintptr_t) (-(offset + 1)) + 1 > base))
        return NULL;
    return (GLvoid *) (base + (uintptr_t) offset);
}

GLvoid *
_mesa_image_address1d(const struct gl_pixelstore_attrib *packing,
		      const GLvoid *image,
		      GLsizei width,
		      GLenum format, GLenum type,
		      GLint column)
{
    return _mesa_image_address(1, packing, image, width, 1,
			       format, type, 0, 0, column);
}


GLvoid *
_mesa_image_address2d(const struct gl_pixelstore_attrib *packing,
		      const GLvoid *image,
		      GLsizei width, GLsizei height,
		      GLenum format, GLenum type,
		      GLint row, GLint column)
{
    return _mesa_image_address(2, packing, image, width, height,
			       format, type, 0, row, column);
}


GLvoid *
_mesa_image_address3d(const struct gl_pixelstore_attrib *packing,
		      const GLvoid *image,
		      GLsizei width, GLsizei height,
		      GLenum format, GLenum type,
		      GLint img, GLint row, GLint column)
{
    return _mesa_image_address(3, packing, image, width, height,
			       format, type, img, row, column);
}



