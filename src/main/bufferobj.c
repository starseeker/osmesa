/*
 * Mesa 3-D graphics library
 * Version:  6.5.1
 *
 * Copyright (C) 1999-2006  Brian Paul   All Rights Reserved.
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


/**
 * \file bufferobj.c
 * \brief Functions for the GL_ARB_vertex_buffer_object extension.
 * \author Brian Paul, Ian Romanick
 */


#include "glheader.h"
#include "hash.h"
#include "imports.h"
#include "image.h"
#include "context.h"
#include "bufferobj.h"


/**
 * Get the buffer object bound to the specified target in a GL context.
 *
 * \param ctx     GL context
 * \param target  Buffer object target to be retrieved.  Currently this must
 *                be either \c GL_ARRAY_BUFFER or \c GL_ELEMENT_ARRAY_BUFFER.
 * \return   A pointer to the buffer object bound to \c target in the
 *           specified context or \c NULL if \c target is invalid.
 */
static INLINE struct gl_buffer_object *
get_buffer(GLcontext *ctx, GLenum target)
{
    struct gl_buffer_object * bufObj = NULL;

    switch (target) {
	case GL_ARRAY_BUFFER_ARB:
	    bufObj = ctx->Array.ArrayBufferObj;
	    break;
	case GL_ELEMENT_ARRAY_BUFFER_ARB:
	    bufObj = ctx->Array.ElementArrayBufferObj;
	    break;
	case GL_PIXEL_PACK_BUFFER_EXT:
	    bufObj = ctx->Pack.BufferObj;
	    break;
	case GL_PIXEL_UNPACK_BUFFER_EXT:
	    bufObj = ctx->Unpack.BufferObj;
	    break;
	default:
	    /* error must be recorded by caller */
	    return NULL;
    }

    /* bufObj should point to NullBufferObj or a user-created buffer object */
    ASSERT(bufObj);

    return bufObj;
}


/**
 * Tests the subdata range parameters and sets the GL error code for
 * \c glBufferSubDataARB and \c glGetBufferSubDataARB.
 *
 * \param ctx     GL context.
 * \param target  Buffer object target on which to operate.
 * \param offset  Offset of the first byte of the subdata range.
 * \param size    Size, in bytes, of the subdata range.
 * \param caller  Name of calling function for recording errors.
 * \return   A pointer to the buffer object bound to \c target in the
 *           specified context or \c NULL if any of the parameter or state
 *           conditions for \c glBufferSubDataARB or \c glGetBufferSubDataARB
 *           are invalid.
 *
 * \sa glBufferSubDataARB, glGetBufferSubDataARB
 */
static struct gl_buffer_object *
buffer_object_subdata_range_good(GLcontext * ctx, GLenum target,
				 GLintptrARB offset, GLsizeiptrARB size,
				 const char *caller)
{
    struct gl_buffer_object *bufObj;

    if (size < 0) {
	_mesa_error(ctx, GL_INVALID_VALUE, "%s(size < 0)", caller);
	return NULL;
    }

    if (offset < 0) {
	_mesa_error(ctx, GL_INVALID_VALUE, "%s(offset < 0)", caller);
	return NULL;
    }

    bufObj = get_buffer(ctx, target);
    if (!bufObj) {
	_mesa_error(ctx, GL_INVALID_ENUM, "%s(target)", caller);
	return NULL;
    }
    if (bufObj->Name == 0) {
	_mesa_error(ctx, GL_INVALID_OPERATION, "%s", caller);
	return NULL;
    }
    if (offset > bufObj->Size || size > bufObj->Size - offset) {
	_mesa_error(ctx, GL_INVALID_VALUE,
		    "%s(size + offset > buffer size)", caller);
	return NULL;
    }
    if (bufObj->Pointer) {
	/* Buffer is currently mapped */
	_mesa_error(ctx, GL_INVALID_OPERATION, "%s", caller);
	return NULL;
    }

    return bufObj;
}


/**
 * Allocate and initialize a new buffer object.
 *
 * This function is intended to be called via
 * \c dd_function_table::NewBufferObject.
 */
struct gl_buffer_object *
_mesa_new_buffer_object(GLcontext *ctx, GLuint name, GLenum target)
{
    struct gl_buffer_object *obj;

    (void) ctx;

    obj = MALLOC_STRUCT(gl_buffer_object);
    if (obj)
        _mesa_initialize_buffer_object(obj, name, target);
    return obj;
}


#ifdef OSMESA_TEST_ALLOCATIONS
_glthread_DECLARE_STATIC_MUTEX(BufferCountLock);
static GLint LiveBuffers;
PUBLIC GLint
_mesa_test_live_buffers(void)
{
    GLint count;
    _glthread_LOCK_MUTEX(BufferCountLock);
    count = LiveBuffers;
    _glthread_UNLOCK_MUTEX(BufferCountLock);
    return count;
}
#endif

/**
 * Delete a buffer object.
 *
 * This function is intended to be called via
 * \c dd_function_table::DeleteBuffer.
 */
void
_mesa_delete_buffer_object(GLcontext *ctx, struct gl_buffer_object *bufObj)
{
    (void) ctx;
    if (!bufObj) return;
#ifdef OSMESA_TEST_ALLOCATIONS
    if (bufObj->Name) {
        _glthread_LOCK_MUTEX(BufferCountLock);
        LiveBuffers--;
        _glthread_UNLOCK_MUTEX(BufferCountLock);
    }
#endif
    if (bufObj->Data)
	free(bufObj->Data);
    _glthread_DESTROY_MUTEX(bufObj->Mutex);
    free(bufObj);
}


void
_mesa_adjust_buffer_object_refcount(GLcontext *ctx,
                                   struct gl_buffer_object *obj, GLint step)
{
    GLboolean destroy;
    /* The per-context default buffer lives until context destruction. */
    if (!obj || !obj->Name) return;
    _glthread_LOCK_MUTEX(obj->Mutex);
    assert(obj->RefCount > 0);
    obj->RefCount += step;
    assert(obj->RefCount >= 0);
    destroy = obj->RefCount == 0;
    _glthread_UNLOCK_MUTEX(obj->Mutex);
    if (destroy)
        ctx->Driver.DeleteBuffer(ctx, obj);
}

void
_mesa_reference_buffer_object(GLcontext *ctx, struct gl_buffer_object **ptr,
                              struct gl_buffer_object *obj)
{
    struct gl_buffer_object *old = *ptr;
    if (old == obj) return;
    _mesa_adjust_buffer_object_refcount(ctx, obj, 1);
    *ptr = obj;
    _mesa_adjust_buffer_object_refcount(ctx, old, -1);
}

#ifdef OSMESA_TEST_ALLOCATIONS
PUBLIC GLint
_mesa_test_buffer_refcount(GLuint name)
{
    GET_CURRENT_CONTEXT(ctx);
    struct gl_buffer_object *obj = _mesa_lookup_bufferobj(ctx, name);
    GLint count = -1;
    if (obj) {
        _glthread_LOCK_MUTEX(obj->Mutex);
        count = obj->RefCount;
        _glthread_UNLOCK_MUTEX(obj->Mutex);
    }
    return count;
}
#endif

void
_mesa_unbind_buffer_object(GLcontext *ctx, struct gl_buffer_object *bufObj)
{
    _mesa_adjust_buffer_object_refcount(ctx, bufObj, -1);
}


/**
 * Initialize a buffer object to default values.
 */
void
_mesa_initialize_buffer_object(struct gl_buffer_object *obj,
			       GLuint name, GLenum target)
{
    (void) target;

    _mesa_bzero(obj, sizeof(struct gl_buffer_object));
    _glthread_INIT_MUTEX(obj->Mutex);
    obj->RefCount = 1;
    obj->Name = name;
#ifdef OSMESA_TEST_ALLOCATIONS
    if (name) {
        _glthread_LOCK_MUTEX(BufferCountLock);
        LiveBuffers++;
        _glthread_UNLOCK_MUTEX(BufferCountLock);
    }
#endif
    obj->Usage = GL_STATIC_DRAW_ARB;
    obj->Access = GL_READ_WRITE_ARB;
}


/**
 * Add the given buffer object to the buffer object pool.
 */
void
_mesa_save_buffer_object(GLcontext *ctx, struct gl_buffer_object *obj)
{
    if (obj->Name > 0) {
	/* insert into hash table */
	_mesa_HashInsert(ctx->Shared->BufferObjects, obj->Name, obj);
    }
}


/**
 * Remove the given buffer object from the buffer object pool.
 * Do not deallocate the buffer object though.
 */
void
_mesa_remove_buffer_object(GLcontext *ctx, struct gl_buffer_object *bufObj)
{
    if (bufObj->Name > 0) {
	/* remove from hash table */
	_mesa_HashRemove(ctx->Shared->BufferObjects, bufObj->Name);
    }
}


/**
 * Allocate space for and store data in a buffer object.  Any data that was
 * previously stored in the buffer object is lost.  If \c data is \c NULL,
 * memory will be allocated, but no copy will occur.
 *
 * This function is intended to be called via
 * \c dd_function_table::BufferData.  This function need not set GL error
 * codes.  The input parameters will have been tested before calling.
 *
 * \param ctx     GL context.
 * \param target  Buffer object target on which to operate.
 * \param size    Size, in bytes, of the new data store.
 * \param data    Pointer to the data to store in the buffer object.  This
 *                pointer may be \c NULL.
 * \param usage   Hints about how the data will be used.
 * \param bufObj  Object to be used.
 *
 * \sa glBufferDataARB, dd_function_table::BufferData.
 */
void
_mesa_buffer_data(GLcontext *ctx, GLenum target, GLsizeiptrARB size,
		  const GLvoid * data, GLenum usage,
		  struct gl_buffer_object * bufObj)
{
    void * new_data;

    (void) target;

    new_data = _mesa_realloc(bufObj->Data, bufObj->Size, size);
    if (new_data || size == 0) {
	bufObj->Data = (GLubyte *) new_data;
	bufObj->Size = size;
	bufObj->Usage = usage;

	if (data) {
	    memcpy(bufObj->Data, data, size);
	}
    } else {
	/* glBufferData is specified to report allocation failure.  More
	 * importantly, _mesa_realloc now preserves the preceding store, so a
	 * failed grow can never leave a live buffer object pointing at freed
	 * memory. */
	_mesa_error(ctx, GL_OUT_OF_MEMORY, "glBufferDataARB");
    }
}


/**
 * Replace data in a subrange of buffer object.  If the data range
 * specified by \c size + \c offset extends beyond the end of the buffer or
 * if \c data is \c NULL, no copy is performed.
 *
 * This function is intended to be called by
 * \c dd_function_table::BufferSubData.  This function need not set GL error
 * codes.  The input parameters will have been tested before calling.
 *
 * \param ctx     GL context.
 * \param target  Buffer object target on which to operate.
 * \param offset  Offset of the first byte to be modified.
 * \param size    Size, in bytes, of the data range.
 * \param data    Pointer to the data to store in the buffer object.
 * \param bufObj  Object to be used.
 *
 * \sa glBufferSubDataARB, dd_function_table::BufferSubData.
 */
void
_mesa_buffer_subdata(GLcontext *ctx, GLenum target, GLintptrARB offset,
		     GLsizeiptrARB size, const GLvoid * data,
		     struct gl_buffer_object * bufObj)
{
    (void) ctx;
    (void) target;

    /* this should have been caught in _mesa_BufferSubData() */
    ASSERT(offset >= 0 && size >= 0 && offset <= bufObj->Size &&
           size <= bufObj->Size - offset);

    if (size && bufObj->Data) {
	memcpy((GLubyte *) bufObj->Data + offset, data, size);
    }
}


/**
 * Retrieve data from a subrange of buffer object.  If the data range
 * specified by \c size + \c offset extends beyond the end of the buffer or
 * if \c data is \c NULL, no copy is performed.
 *
 * This function is intended to be called by
 * \c dd_function_table::BufferGetSubData.  This function need not set GL error
 * codes.  The input parameters will have been tested before calling.
 *
 * \param ctx     GL context.
 * \param target  Buffer object target on which to operate.
 * \param offset  Offset of the first byte to be modified.
 * \param size    Size, in bytes, of the data range.
 * \param data    Pointer to the data to store in the buffer object.
 * \param bufObj  Object to be used.
 *
 * \sa glBufferGetSubDataARB, dd_function_table::GetBufferSubData.
 */
void
_mesa_buffer_get_subdata(GLcontext *ctx, GLenum target, GLintptrARB offset,
			 GLsizeiptrARB size, GLvoid * data,
			 struct gl_buffer_object * bufObj)
{
    (void) ctx;
    (void) target;

    if (size > 0 && offset >= 0 && offset <= bufObj->Size &&
        size <= bufObj->Size - offset && bufObj->Data) {
	memcpy(data, (GLubyte *) bufObj->Data + offset, size);
    }
}


/**
 * Fallback function called via ctx->Driver.MapBuffer().
 * Hardware drivers that really implement buffer objects should never use
 * this function.
 *
 * The function parameters will have been already tested for errors.
 *
 * \param ctx     GL context.
 * \param target  Buffer object target on which to operate.
 * \param access  Information about how the buffer will be accessed.
 * \param bufObj  Object to be mapped.
 * \return  A pointer to the object's internal data store that can be accessed
 *          by the processor
 *
 * \sa glMapBufferARB, dd_function_table::MapBuffer
 */
void *
_mesa_buffer_map(GLcontext *ctx, GLenum target, GLenum access,
		 struct gl_buffer_object *bufObj)
{
    (void) ctx;
    (void) target;
    (void) access;
    ASSERT(!bufObj->OnCard);
    /* Just return a direct pointer to the data */
    if (bufObj->Pointer) {
	/* already mapped! */
	return NULL;
    }
    bufObj->Pointer = bufObj->Data;
    return bufObj->Pointer;
}


/**
 * Fallback function called via ctx->Driver.MapBuffer().
 * Hardware drivers that really implement buffer objects should never use
 * function.
 *
 * The input parameters will have been already tested for errors.
 *
 * \sa glUnmapBufferARB, dd_function_table::UnmapBuffer
 */
GLboolean
_mesa_buffer_unmap(GLcontext *ctx, GLenum target,
		   struct gl_buffer_object *bufObj)
{
    (void) ctx;
    (void) target;
    ASSERT(!bufObj->OnCard);
    /* XXX we might assert here that bufObj->Pointer is non-null */
    bufObj->Pointer = NULL;
    return GL_TRUE;
}


/**
 * Initialize the state associated with buffer objects
 */
void
_mesa_init_buffer_objects(GLcontext *ctx)
{
    /* Name zero is an immutable sentinel, never refcounted or deleted.
     * Shared vertex arrays may outlive the context that initialized them. */
    static struct gl_buffer_object nullBuffer;
    ctx->Array.NullBufferObj = &nullBuffer;

    ctx->Array.ArrayBufferObj = ctx->Array.NullBufferObj;
    ctx->Array.ElementArrayBufferObj = ctx->Array.NullBufferObj;
}


/**
 * When we're about to read pixel data out of a PBO (via glDrawPixels,
 * glTexImage, etc) or write data into a PBO (via glReadPixels,
 * glGetTexImage, etc) we call this function to check that we're not
 * going to read out of bounds.
 *
 * XXX This would also be a convenient time to check that the PBO isn't
 * currently mapped.  Whoever calls this function should check for that.
 * Remember, we can't use a PBO when it's mapped!
 *
 * \param width  width of image to read/write
 * \param height  height of image to read/write
 * \param depth  depth of image to read/write
 * \param format  format of image to read/write
 * \param type  datatype of image to read/write
 * \param ptr  the user-provided pointer/offset
 * \return GL_TRUE if the PBO access is OK, GL_FALSE if the access would
 *         go out of bounds.
 */
GLboolean
_mesa_validate_pbo_access(GLuint dimensions,
			  const struct gl_pixelstore_attrib *pack,
			  GLsizei width, GLsizei height, GLsizei depth,
			  GLenum format, GLenum type, const GLvoid *ptr)
{
    GLintptr lo, hi;
    uintptr_t base = (uintptr_t) ptr;
    GLsizeiptr size = pack->BufferObj->Size;

    ASSERT(pack->BufferObj->Name != 0);
    if (size < 0 || base > (uintptr_t) size ||
        !_mesa_image_access_bounds(dimensions, pack, width, height, depth,
                                   format, type, &lo, &hi))
        return GL_FALSE;
    /* Do not construct pointers before proving that the complete range,
     * including inverted rows and a partial final bitmap byte, fits. */
    if (lo < 0 && (uintptr_t) (-(lo + 1)) + 1 > base)
        return GL_FALSE;
    if (hi >= 0 && (uintptr_t) hi > (uintptr_t) size - base)
        return GL_FALSE;
    return GL_TRUE;
}


/**
 * Return the gl_buffer_object for the given ID.
 * Always return NULL for ID 0.
 */
struct gl_buffer_object *
_mesa_lookup_bufferobj(GLcontext *ctx, GLuint buffer)
{
    if (buffer == 0)
	return NULL;
    else
	return (struct gl_buffer_object *)
	       _mesa_HashLookup(ctx->Shared->BufferObjects, buffer);
}



/**********************************************************************/
/* API Functions                                                      */
/**********************************************************************/

void GLAPIENTRY
_mesa_BindBufferARB(GLenum target, GLuint buffer)
{
    GET_CURRENT_CONTEXT(ctx);
    struct gl_buffer_object *oldBufObj;
    struct gl_buffer_object *newBufObj = NULL;
    struct gl_buffer_object **bindTarget = NULL;
    ASSERT_OUTSIDE_BEGIN_END(ctx);

    switch (target) {
	case GL_ARRAY_BUFFER_ARB:
	    bindTarget = &ctx->Array.ArrayBufferObj;
	    break;
	case GL_ELEMENT_ARRAY_BUFFER_ARB:
	    bindTarget = &ctx->Array.ElementArrayBufferObj;
	    break;
	case GL_PIXEL_PACK_BUFFER_EXT:
	    bindTarget = &ctx->Pack.BufferObj;
	    break;
	case GL_PIXEL_UNPACK_BUFFER_EXT:
	    bindTarget = &ctx->Unpack.BufferObj;
	    break;
	default:
	    _mesa_error(ctx, GL_INVALID_ENUM, "glBindBufferARB(target)");
	    return;
    }

    /* Get pointer to old buffer object (to be unbound) */
    oldBufObj = get_buffer(ctx, target);

    /*
     * Get pointer to new buffer object (newBufObj)
     */
    if (buffer == 0) {
	/* The spec says there's not a buffer object named 0, but we use
	 * one internally because it simplifies things.
	 */
	newBufObj = ctx->Array.NullBufferObj;
    } else {
	/* non-default buffer object */
        _glthread_LOCK_MUTEX(ctx->Shared->Mutex);
	newBufObj = _mesa_lookup_bufferobj(ctx, buffer);
	if (!newBufObj) {
	    /* if this is a new buffer object id, allocate a buffer object now */
	    ASSERT(ctx->Driver.NewBufferObject);
	    newBufObj = ctx->Driver.NewBufferObject(ctx, buffer, target);
	    if (!newBufObj) {
		_glthread_UNLOCK_MUTEX(ctx->Shared->Mutex);
		_mesa_error(ctx, GL_OUT_OF_MEMORY, "glBindBufferARB");
		return;
	    }
	    _mesa_save_buffer_object(ctx, newBufObj);
	}
        /* Pin the lookup result before deletion can remove its name. */
        _mesa_adjust_buffer_object_refcount(ctx, newBufObj, 1);
        _glthread_UNLOCK_MUTEX(ctx->Shared->Mutex);
    }

    /* Make new binding */
    *bindTarget = newBufObj;

    /* Pass BindBuffer call to device driver */
    if (ctx->Driver.BindBuffer)
	ctx->Driver.BindBuffer(ctx, target, newBufObj);

    /* decr ref count on old buffer obj, delete if needed */
    _mesa_unbind_buffer_object(ctx, oldBufObj);
}


/**
 * Delete a set of buffer objects.
 *
 * \param n      Number of buffer objects to delete.
 * \param ids    Array of \c n buffer object IDs.
 */
void GLAPIENTRY
_mesa_DeleteBuffersARB(GLsizei n, const GLuint *ids)
{
    GET_CURRENT_CONTEXT(ctx);
    GLsizei i;
    ASSERT_OUTSIDE_BEGIN_END(ctx);

    if (n < 0) {
	_mesa_error(ctx, GL_INVALID_VALUE, "glDeleteBuffersARB(n)");
	return;
    }

    _glthread_LOCK_MUTEX(ctx->Shared->Mutex);

    for (i = 0; i < n; i++) {
	struct gl_buffer_object *bufObj = _mesa_lookup_bufferobj(ctx, ids[i]);
	if (bufObj) {
	    /* unbind any vertex pointers bound to this buffer */
	    GLuint j;

	    ASSERT(bufObj->Name == ids[i]);

	    if (ctx->Array.ArrayObj->Vertex.BufferObj == bufObj) {
		_mesa_reference_buffer_object(ctx, &ctx->Array.ArrayObj->Vertex.BufferObj,
                                              ctx->Array.NullBufferObj);
	    }
	    if (ctx->Array.ArrayObj->Normal.BufferObj == bufObj) {
		_mesa_reference_buffer_object(ctx, &ctx->Array.ArrayObj->Normal.BufferObj,
                                              ctx->Array.NullBufferObj);
	    }
	    if (ctx->Array.ArrayObj->Color.BufferObj == bufObj) {
		_mesa_reference_buffer_object(ctx, &ctx->Array.ArrayObj->Color.BufferObj,
                                              ctx->Array.NullBufferObj);
	    }
	    if (ctx->Array.ArrayObj->SecondaryColor.BufferObj == bufObj) {
		_mesa_reference_buffer_object(ctx, &ctx->Array.ArrayObj->SecondaryColor.BufferObj,
                                              ctx->Array.NullBufferObj);
	    }
	    if (ctx->Array.ArrayObj->FogCoord.BufferObj == bufObj) {
		_mesa_reference_buffer_object(ctx, &ctx->Array.ArrayObj->FogCoord.BufferObj,
                                              ctx->Array.NullBufferObj);
	    }
	    if (ctx->Array.ArrayObj->Index.BufferObj == bufObj) {
		_mesa_reference_buffer_object(ctx, &ctx->Array.ArrayObj->Index.BufferObj,
                                              ctx->Array.NullBufferObj);
	    }
	    if (ctx->Array.ArrayObj->EdgeFlag.BufferObj == bufObj) {
		_mesa_reference_buffer_object(ctx, &ctx->Array.ArrayObj->EdgeFlag.BufferObj,
                                              ctx->Array.NullBufferObj);
	    }
	    for (j = 0; j < MAX_TEXTURE_UNITS; j++) {
		if (ctx->Array.ArrayObj->TexCoord[j].BufferObj == bufObj) {
		    _mesa_reference_buffer_object(ctx, &ctx->Array.ArrayObj->TexCoord[j].BufferObj,
                                              ctx->Array.NullBufferObj);
		}
	    }
	    for (j = 0; j < VERT_ATTRIB_MAX; j++) {
		if (ctx->Array.ArrayObj->VertexAttrib[j].BufferObj == bufObj) {
		    _mesa_reference_buffer_object(ctx, &ctx->Array.ArrayObj->VertexAttrib[j].BufferObj,
                                              ctx->Array.NullBufferObj);
		}
	    }

	    if (ctx->Array.ArrayBufferObj == bufObj) {
		_mesa_BindBufferARB(GL_ARRAY_BUFFER_ARB, 0);
	    }
	    if (ctx->Array.ElementArrayBufferObj == bufObj) {
		_mesa_BindBufferARB(GL_ELEMENT_ARRAY_BUFFER_ARB, 0);
	    }

	    if (ctx->Pack.BufferObj == bufObj) {
		_mesa_BindBufferARB(GL_PIXEL_PACK_BUFFER_EXT, 0);
	    }
	    if (ctx->Unpack.BufferObj == bufObj) {
		_mesa_BindBufferARB(GL_PIXEL_UNPACK_BUFFER_EXT, 0);
	    }

	    /* The ID is immediately freed for re-use */
	    _mesa_remove_buffer_object(ctx, bufObj);
	    _mesa_unbind_buffer_object(ctx, bufObj);
	}
    }

    _glthread_UNLOCK_MUTEX(ctx->Shared->Mutex);
}


/**
 * Generate a set of unique buffer object IDs and store them in \c buffer.
 *
 * \param n       Number of IDs to generate.
 * \param buffer  Array of \c n locations to store the IDs.
 */
void GLAPIENTRY
_mesa_GenBuffersARB(GLsizei n, GLuint *buffer)
{
    GET_CURRENT_CONTEXT(ctx);
    GLuint first;
    GLint i;
    ASSERT_OUTSIDE_BEGIN_END(ctx);

    if (n < 0) {
	_mesa_error(ctx, GL_INVALID_VALUE, "glGenBuffersARB");
	return;
    }

    if (!buffer) {
	return;
    }

    /*
     * This must be atomic (generation and allocation of buffer object IDs)
     */
    _glthread_LOCK_MUTEX(ctx->Shared->Mutex);

    first = _mesa_HashFindFreeKeyBlock(ctx->Shared->BufferObjects, n);

    /* Allocate new, empty buffer objects and return identifiers */
    for (i = 0; i < n; i++) {
	struct gl_buffer_object *bufObj;
	GLuint name = first + i;
	GLenum target = 0;
	bufObj = ctx->Driver.NewBufferObject(ctx, name, target);
	if (!bufObj) {
	    _glthread_UNLOCK_MUTEX(ctx->Shared->Mutex);
	    _mesa_error(ctx, GL_OUT_OF_MEMORY, "glGenBuffersARB");
	    return;
	}
	_mesa_save_buffer_object(ctx, bufObj);
	buffer[i] = first + i;
    }

    _glthread_UNLOCK_MUTEX(ctx->Shared->Mutex);
}


/**
 * Determine if ID is the name of a buffer object.
 *
 * \param id  ID of the potential buffer object.
 * \return  \c GL_TRUE if \c id is the name of a buffer object,
 *          \c GL_FALSE otherwise.
 */
GLboolean GLAPIENTRY
_mesa_IsBufferARB(GLuint id)
{
    struct gl_buffer_object *bufObj;
    GET_CURRENT_CONTEXT(ctx);
    ASSERT_OUTSIDE_BEGIN_END_WITH_RETVAL(ctx, GL_FALSE);

    _glthread_LOCK_MUTEX(ctx->Shared->Mutex);
    bufObj = _mesa_lookup_bufferobj(ctx, id);
    _glthread_UNLOCK_MUTEX(ctx->Shared->Mutex);

    return bufObj ? GL_TRUE : GL_FALSE;
}


void GLAPIENTRY
_mesa_BufferDataARB(GLenum target, GLsizeiptrARB size,
		    const GLvoid * data, GLenum usage)
{
    GET_CURRENT_CONTEXT(ctx);
    struct gl_buffer_object *bufObj;
    ASSERT_OUTSIDE_BEGIN_END(ctx);

    if (size < 0) {
	_mesa_error(ctx, GL_INVALID_VALUE, "glBufferDataARB(size < 0)");
	return;
    }

    switch (usage) {
	case GL_STREAM_DRAW_ARB:
	case GL_STREAM_READ_ARB:
	case GL_STREAM_COPY_ARB:
	case GL_STATIC_DRAW_ARB:
	case GL_STATIC_READ_ARB:
	case GL_STATIC_COPY_ARB:
	case GL_DYNAMIC_DRAW_ARB:
	case GL_DYNAMIC_READ_ARB:
	case GL_DYNAMIC_COPY_ARB:
	    /* OK */
	    break;
	default:
	    _mesa_error(ctx, GL_INVALID_ENUM, "glBufferDataARB(usage)");
	    return;
    }

    bufObj = get_buffer(ctx, target);
    if (!bufObj) {
	_mesa_error(ctx, GL_INVALID_ENUM, "glBufferDataARB(target)");
	return;
    }
    if (bufObj->Name == 0) {
	_mesa_error(ctx, GL_INVALID_OPERATION, "glBufferDataARB");
	return;
    }

    if (bufObj->Pointer) {
	ctx->Driver.UnmapBuffer(ctx, target, bufObj);
	bufObj->Access = GL_READ_WRITE_ARB;
	bufObj->Pointer = NULL;
    }

    ASSERT(ctx->Driver.BufferData);

    /* Give the buffer object to the driver!  <data> may be null! */
    ctx->Driver.BufferData(ctx, target, size, data, usage, bufObj);
}


void GLAPIENTRY
_mesa_BufferSubDataARB(GLenum target, GLintptrARB offset,
		       GLsizeiptrARB size, const GLvoid * data)
{
    GET_CURRENT_CONTEXT(ctx);
    struct gl_buffer_object *bufObj;
    ASSERT_OUTSIDE_BEGIN_END(ctx);

    bufObj = buffer_object_subdata_range_good(ctx, target, offset, size,
	     "glBufferSubDataARB");
    if (!bufObj) {
	/* error already recorded */
	return;
    }

    ASSERT(ctx->Driver.BufferSubData);
    ctx->Driver.BufferSubData(ctx, target, offset, size, data, bufObj);
}


void GLAPIENTRY
_mesa_GetBufferSubDataARB(GLenum target, GLintptrARB offset,
			  GLsizeiptrARB size, void * data)
{
    GET_CURRENT_CONTEXT(ctx);
    struct gl_buffer_object *bufObj;
    ASSERT_OUTSIDE_BEGIN_END(ctx);

    bufObj = buffer_object_subdata_range_good(ctx, target, offset, size,
	     "glGetBufferSubDataARB");
    if (!bufObj) {
	/* error already recorded */
	return;
    }

    ASSERT(ctx->Driver.GetBufferSubData);
    ctx->Driver.GetBufferSubData(ctx, target, offset, size, data, bufObj);
}


void * GLAPIENTRY
_mesa_MapBufferARB(GLenum target, GLenum access)
{
    GET_CURRENT_CONTEXT(ctx);
    struct gl_buffer_object * bufObj;
    ASSERT_OUTSIDE_BEGIN_END_WITH_RETVAL(ctx, NULL);

    switch (access) {
	case GL_READ_ONLY_ARB:
	case GL_WRITE_ONLY_ARB:
	case GL_READ_WRITE_ARB:
	    /* OK */
	    break;
	default:
	    _mesa_error(ctx, GL_INVALID_ENUM, "glMapBufferARB(access)");
	    return NULL;
    }

    bufObj = get_buffer(ctx, target);
    if (!bufObj) {
	_mesa_error(ctx, GL_INVALID_ENUM, "glMapBufferARB(target)");
	return NULL;
    }
    if (bufObj->Name == 0) {
	_mesa_error(ctx, GL_INVALID_OPERATION, "glMapBufferARB");
	return NULL;
    }
    if (bufObj->Pointer) {
	_mesa_error(ctx, GL_INVALID_OPERATION, "glMapBufferARB(already mapped)");
	return NULL;
    }

    ASSERT(ctx->Driver.MapBuffer);
    bufObj->Pointer = ctx->Driver.MapBuffer(ctx, target, access, bufObj);
    if (!bufObj->Pointer) {
	_mesa_error(ctx, GL_OUT_OF_MEMORY, "glMapBufferARB(access)");
    }

    bufObj->Access = access;

    return bufObj->Pointer;
}


GLboolean GLAPIENTRY
_mesa_UnmapBufferARB(GLenum target)
{
    GET_CURRENT_CONTEXT(ctx);
    struct gl_buffer_object *bufObj;
    GLboolean status = GL_TRUE;
    ASSERT_OUTSIDE_BEGIN_END_WITH_RETVAL(ctx, GL_FALSE);

    bufObj = get_buffer(ctx, target);
    if (!bufObj) {
	_mesa_error(ctx, GL_INVALID_ENUM, "glUnmapBufferARB(target)");
	return GL_FALSE;
    }
    if (bufObj->Name == 0) {
	_mesa_error(ctx, GL_INVALID_OPERATION, "glUnmapBufferARB");
	return GL_FALSE;
    }
    if (!bufObj->Pointer) {
	_mesa_error(ctx, GL_INVALID_OPERATION, "glUnmapBufferARB");
	return GL_FALSE;
    }

    if (ctx->Driver.UnmapBuffer) {
	status = ctx->Driver.UnmapBuffer(ctx, target, bufObj);
    }

    bufObj->Access = GL_READ_WRITE_ARB; /* initial value, OK? */
    bufObj->Pointer = NULL;

    return status;
}


void GLAPIENTRY
_mesa_GetBufferParameterivARB(GLenum target, GLenum pname, GLint *params)
{
    GET_CURRENT_CONTEXT(ctx);
    struct gl_buffer_object *bufObj;
    ASSERT_OUTSIDE_BEGIN_END(ctx);

    bufObj = get_buffer(ctx, target);
    if (!bufObj) {
	_mesa_error(ctx, GL_INVALID_ENUM, "GetBufferParameterivARB(target)");
	return;
    }
    if (bufObj->Name == 0) {
	_mesa_error(ctx, GL_INVALID_OPERATION, "GetBufferParameterivARB");
	return;
    }

    switch (pname) {
	case GL_BUFFER_SIZE_ARB:
	    *params = (GLint) bufObj->Size;
	    break;
	case GL_BUFFER_USAGE_ARB:
	    *params = bufObj->Usage;
	    break;
	case GL_BUFFER_ACCESS_ARB:
	    *params = bufObj->Access;
	    break;
	case GL_BUFFER_MAPPED_ARB:
	    *params = (bufObj->Pointer != NULL);
	    break;
	default:
	    _mesa_error(ctx, GL_INVALID_ENUM, "glGetBufferParameterivARB(pname)");
	    return;
    }
}


void GLAPIENTRY
_mesa_GetBufferPointervARB(GLenum target, GLenum pname, GLvoid **params)
{
    GET_CURRENT_CONTEXT(ctx);
    struct gl_buffer_object * bufObj;
    ASSERT_OUTSIDE_BEGIN_END(ctx);

    if (pname != GL_BUFFER_MAP_POINTER_ARB) {
	_mesa_error(ctx, GL_INVALID_ENUM, "glGetBufferPointervARB(pname)");
	return;
    }

    bufObj = get_buffer(ctx, target);
    if (!bufObj) {
	_mesa_error(ctx, GL_INVALID_ENUM, "glGetBufferPointervARB(target)");
	return;
    }
    if (bufObj->Name == 0) {
	_mesa_error(ctx, GL_INVALID_OPERATION, "glGetBufferPointervARB");
	return;
    }

    *params = bufObj->Pointer;
}

/*
 * Local Variables:
 * tab-width: 8
 * mode: C
 * indent-tabs-mode: t
 * c-file-style: "stroustrup"
 * End:
 * ex: shiftwidth=4 tabstop=8
 */
