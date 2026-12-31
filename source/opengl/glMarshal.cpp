/*
 *  Copyright (C) 2012-2025  The BoxedWine Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA 02111-1307, USA.
 */

#include "boxedwine.h"

#ifdef BOXEDWINE_OPENGL
#include GLH
#include "glcommon.h"
#include "glMarshal.h"

#define MARSHAL_TYPE(type, p, m, s) type* buffer##p; U32 buffer##p##_len; type* marshal##p(CPU* cpu, U32 address, U32 count) {if (!address) return nullptr; if (!count) return (type*)address; if (buffer##p && buffer##p##_len<count) { delete[] buffer##p; buffer##p=nullptr;} if (!buffer##p) {buffer##p = new type[count]; buffer##p##_len = count;}for (U32 i=0;i<count;i++) {buffer##p[i] = cpu->memory->read##m(address);address+=s;} return buffer##p;}

U32 marshalTypeSize(U32 type) {
    switch (type) {
    case GL_UNSIGNED_BYTE: return 1;
    case GL_BYTE: return 1;
    case GL_2_BYTES: return 2;
    case GL_UNSIGNED_SHORT: return 2;
    case GL_SHORT: return 2;
    case GL_3_BYTES: return 3;
    case GL_4_BYTES: return 4;
    case GL_FLOAT: return 4;
    case GL_UNSIGNED_INT: return 4;
    case GL_INT: return 4;
    default:
        kpanic_fmt("marshalType unknown type: %d", type);
        return 1;
    }
}

const GLvoid* marshalType(CPU* cpu, U32 type, U32 count, U32 address, bool allowLinearMemory) {
    const GLvoid* data= nullptr;

    if (!address)
        return nullptr;

    U32 len = count * marshalTypeSize(type);
    U32 page = address >> K_PAGE_SHIFT;
    U32 pageStop = (address + len - 1) >> K_PAGE_SHIFT;
    if (page == pageStop && cpu->memory->canRead(page) && cpu->memory->canWrite(page)) {
        return (const GLvoid*)cpu->memory->getRamPtr(address, len, false);
    }

    switch (type) {
        case GL_UNSIGNED_BYTE:
            data = marshalArray<GLubyte>(cpu, address, count, allowLinearMemory);
            break;
        case GL_BYTE: 
            data = marshalArray<GLbyte>(cpu, address, count, allowLinearMemory);
            break;
        case GL_2_BYTES:
            data = marshalArray<GLbyte>(cpu, address, count*2, allowLinearMemory);
            break;
        case GL_UNSIGNED_SHORT:
            data = marshalArray<GLushort>(cpu, address, count, allowLinearMemory);
            break;
        case GL_SHORT: 
            data = marshalArray<GLshort>(cpu, address, count, allowLinearMemory);
            break;
        case GL_3_BYTES:
            data = marshalArray<GLbyte>(cpu, address, count*3, allowLinearMemory);
            break;
        case GL_4_BYTES:
            data = marshalArray<GLbyte>(cpu, address, count*4, allowLinearMemory);
            break;
        case GL_FLOAT:
            data = marshalArray<GLfloat>(cpu, address, count, allowLinearMemory);
            break;
        case GL_UNSIGNED_INT:
            data = marshalArray<GLuint>(cpu, address, count, allowLinearMemory);
            break;
        case GL_INT:
            data = marshalArray<GLint>(cpu, address, count, allowLinearMemory);
            break;
        default:
            kpanic_fmt("marshalType unknown type: %d", type);
    }
    return data;
}

void marshalBackType(CPU* cpu, U32 type, U32 count, GLvoid* buffer, U32 address) {
    if (!address)
        return;
    switch (type) {
        case GL_UNSIGNED_BYTE:
            marshalBackArray<GLubyte>(cpu, (GLubyte*)buffer, address, count);
            break;
        case GL_BYTE: 
            marshalBackArray<GLbyte>(cpu, (GLbyte*)buffer, address, count);
            break;
        case GL_2_BYTES:
            marshalBackArray<GLbyte>(cpu, (GLbyte*)buffer, address, count*2);
            break;
        case GL_UNSIGNED_SHORT:
            marshalBackArray<GLushort>(cpu, (GLushort*)buffer, address, count);
            break;
        case GL_SHORT: 
            marshalBackArray<GLshort>(cpu, (GLshort*)buffer, address, count);
            break;
        case GL_3_BYTES:
            marshalBackArray<GLbyte>(cpu, (GLbyte*)buffer, address, count*3);
            break;
        case GL_4_BYTES:
            marshalBackArray<GLbyte>(cpu, (GLbyte*)buffer, address, count*4);
            break;
        case GL_FLOAT:
            marshalBackArray<GLfloat>(cpu, (GLfloat*)buffer, address, count);
            break;
        case GL_UNSIGNED_INT:
            marshalBackArray<GLuint>(cpu, (GLuint*)buffer, address, count);
            break;
        case GL_INT:
            marshalBackArray<GLint>(cpu, (GLint*)buffer, address, count);
            break;
        default:
            kpanic_fmt("marshalType unknown type: %d", type);
    }
}

MarshalReadWriteType::~MarshalReadWriteType() {
    if (buffer) {
        marshalBackType(cpu, type, count, buffer, address);
    }
}

GLvoid* MarshalReadWriteType::getPtr() {
    if (!buffer) {
        U64 bytes = (U64)count * marshalTypeSize(type);
        if (address && bytes <= 0xffffffffULL) {
            if (U8* linear = cpu->memory->getLinearRamPtr(address, (U32)bytes, true)) {
                return linear;
            }
        }
        buffer = (GLvoid*)marshalType(cpu, type, count, address, false);
    }
    return buffer;
}

const GLvoid* marshalPixel(CPU* cpu, GLenum format, GLenum type, U32 pixel) {
    int len = components_in_format (format);
    
    if (!pixel)
        return nullptr;

    switch (type) {
    case GL_UNSIGNED_BYTE_3_3_2:
    case GL_UNSIGNED_BYTE_2_3_3_REV:
        return marshalArray<GLubyte>(cpu, pixel, 1);
    case GL_UNSIGNED_BYTE:
        return marshalArray<GLubyte>(cpu, pixel, len);
    case GL_BYTE:
        return marshalArray<GLbyte>(cpu, pixel, len);
    case GL_BITMAP:
        return marshalArray<GLubyte>(cpu, pixel, (len + 7) / 8);
    case GL_UNSIGNED_SHORT_5_6_5:
    case GL_UNSIGNED_SHORT_5_6_5_REV:
    case GL_UNSIGNED_SHORT_4_4_4_4:
    case GL_UNSIGNED_SHORT_4_4_4_4_REV:
    case GL_UNSIGNED_SHORT_5_5_5_1:
    case GL_UNSIGNED_SHORT_1_5_5_5_REV:
        return marshalArray<GLushort>(cpu, pixel, 1);
    case GL_UNSIGNED_SHORT:
        return marshalArray<GLushort>(cpu, pixel, len);
    case GL_SHORT:
        return marshalArray<GLshort>(cpu, pixel, len);
    case GL_UNSIGNED_INT_8_8_8_8:
    case GL_UNSIGNED_INT_8_8_8_8_REV:
    case GL_UNSIGNED_INT_10_10_10_2:
    case GL_UNSIGNED_INT_2_10_10_10_REV:
    case GL_UNSIGNED_INT_10F_11F_11F_REV:
    case GL_UNSIGNED_INT_5_9_9_9_REV:
        return marshalArray<GLuint>(cpu, pixel, 1);
    case GL_UNSIGNED_INT:
        return marshalArray<GLuint>(cpu, pixel, len);
    case GL_INT:
        return marshalArray<GLint>(cpu, pixel, len);
    case GL_FLOAT:
        return marshalArray<GLfloat>(cpu, pixel, len);
    default:
        kpanic_fmt("glcommongl.c marshalPixels uknown type: %d", type);
        return nullptr;
    }
}

#ifdef __EMSCRIPTEN__
// Returns a pixel-store setting, or -1 if there is no context on this thread
// or the context does not know the setting. In Chrome each getParameter() call
// for one of these can wait for the GPU process, so ask once and then follow
// pixelStorei(). The values live on the context object itself: they switch and
// disappear with the context, and every caller of pixelStorei() is seen.
EM_JS(int, boxedwine_get_pixel_store, (int pname), {
    var gl = GLctx;
    if (!gl) return -1;
    var known = gl.boxedwinePixelStore;
    if (!known) {
        known = gl.boxedwinePixelStore = new Map();
        var pixelStorei = gl.pixelStorei;
        gl.pixelStorei = function(name, value) {
            pixelStorei.call(gl, name, value);
            // GL rejects any other value and keeps the old setting.
            var isAlignment = name == 0x0CF5 || name == 0x0D05; // GL_UNPACK_ALIGNMENT, GL_PACK_ALIGNMENT
            var valid = isAlignment ? value == 1 || value == 2 || value == 4 || value == 8 : value >= 0;
            if (valid && known.has(name)) known.set(name, value);
        };
    }
    var value = known.get(pname);
    if (value === undefined) {
        value = gl.getParameter(pname);
        if (typeof value != 'number') return -1;
        known.set(pname, value);
    }
    return value;
});
#endif

void getPixelStore(GLenum pname, GLint* value) {
#ifdef __EMSCRIPTEN__
    GLint known = boxedwine_get_pixel_store(pname);
    if (known >= 0) {
        *value = known;
        return;
    }
#endif
    GL_FUNC(pglGetIntegerv)(pname, value);
}

U32 getPixelsLen(bool read, U32 dimensions, GLsizei width, GLsizei height, GLsizei depth, GLenum format, GLenum type, int& bytes_per_comp, int& isSigned) {
    int bytes_per_row = 0;
    int bytes_per_image = 0;
    int remainder = 0;
    int bytes_per_pixel = 0;
    int bytes_per_pixel_for_skip = 0;

    GLint skipPixels = 0;
    GLint skipRows = 0;
    GLint alignment = 1;
    GLint pixels_per_row = 0;
    GLint skipImages = 0;
    GLint imageHeight = 0;

    if (read) {
        getPixelStore(GL_UNPACK_ROW_LENGTH, &pixels_per_row);
        getPixelStore(GL_UNPACK_SKIP_PIXELS, &skipPixels);
        getPixelStore(GL_UNPACK_SKIP_ROWS, &skipRows);
        getPixelStore(GL_UNPACK_ALIGNMENT, &alignment);
        if (dimensions == 3) {
            getPixelStore(GL_UNPACK_SKIP_IMAGES, &skipImages);
            getPixelStore(GL_UNPACK_IMAGE_HEIGHT, &imageHeight);
        }
    } else {
        getPixelStore(GL_PACK_ROW_LENGTH, &pixels_per_row);
        getPixelStore(GL_PACK_SKIP_PIXELS, &skipPixels);
        getPixelStore(GL_PACK_SKIP_ROWS, &skipRows);
        getPixelStore(GL_PACK_ALIGNMENT, &alignment);
        if (dimensions == 3) {
            getPixelStore(GL_PACK_SKIP_IMAGES, &skipImages);
            getPixelStore(GL_PACK_IMAGE_HEIGHT, &imageHeight);
        }
    }
    if (!pixels_per_row)
        pixels_per_row = width;
    if (type == GL_BITMAP) {
        bytes_per_comp = 1;
        bytes_per_pixel_for_skip = 1;
        bytes_per_row = (pixels_per_row + 7) / 8;
    } else {
        bytes_per_pixel = get_bytes_per_pixel(format, type);
        if (bytes_per_pixel <= 0) {
            kpanic_fmt("getPixelsLen unsupported format/type combination: format=0x%x type=0x%x", format, type);
            return 0;
        }
        bytes_per_pixel_for_skip = bytes_per_pixel;
        bytes_per_row = pixels_per_row * bytes_per_pixel;
    }
    remainder = bytes_per_row % alignment;
    if (remainder > 0)
        bytes_per_row += (alignment - remainder);
    bytes_per_image = ((imageHeight > 0) ? imageHeight : height) * bytes_per_row;

    switch (type) {
    case GL_UNSIGNED_BYTE_3_3_2:
    case GL_UNSIGNED_BYTE_2_3_3_REV:
    case GL_UNSIGNED_BYTE:
        bytes_per_comp = 1;
        break;
    case GL_BYTE:
        bytes_per_comp = 1;
        isSigned = 1;
        break;
    case GL_BITMAP:
        break;
    case GL_UNSIGNED_SHORT_5_6_5:
    case GL_UNSIGNED_SHORT_5_6_5_REV:
    case GL_UNSIGNED_SHORT_4_4_4_4:
    case GL_UNSIGNED_SHORT_4_4_4_4_REV:
    case GL_UNSIGNED_SHORT_5_5_5_1:
    case GL_UNSIGNED_SHORT_1_5_5_5_REV:
    case GL_UNSIGNED_SHORT:
    case GL_HALF_FLOAT_ARB:
        bytes_per_comp = 2;
        break;
    case GL_SHORT:
        bytes_per_comp = 2;
        isSigned = 1;
        break;
    case GL_UNSIGNED_INT_24_8:
    case GL_UNSIGNED_INT_8_8_8_8:
    case GL_UNSIGNED_INT_8_8_8_8_REV:
    case GL_UNSIGNED_INT_10_10_10_2:
    case GL_UNSIGNED_INT_2_10_10_10_REV:
    case GL_UNSIGNED_INT_10F_11F_11F_REV:
    case GL_UNSIGNED_INT_5_9_9_9_REV:
    case GL_UNSIGNED_INT:
        bytes_per_comp = 4;
        break;
    case GL_INT:
        bytes_per_comp = 4;
        isSigned = 1;
        break;
    case GL_FLOAT:
        bytes_per_comp = 0;
        break;
    default:
        kpanic_fmt("glcommongl.c getPixelsLen uknown type: %d", type);
    }

    U64 priorImages = (U64)skipImages + (depth > 0 ? (U64)depth - 1 : 0);
    U64 priorRows = (U64)skipRows + (height > 0 ? (U64)height - 1 : 0);
    U64 rowBytes = type == GL_BITMAP ? ((U64)width + 7) / 8 : (U64)width * (U64)bytes_per_pixel;
    U64 len = priorImages * (U64)bytes_per_image +
        priorRows * (U64)bytes_per_row +
        (U64)skipPixels * (U64)bytes_per_pixel_for_skip +
        rowBytes;
    if (len > 0xffffffffu) {
        kpanic_fmt("getPixelsLen too large: %" PRIu64, len);
        return 0;
    }
    return (U32)len;
}

const GLvoid* marshalPixels(CPU* cpu, int bytes_per_comp, int isSigned, U32 pixels, U32 len, bool allowLinearMemory = true) {
    if (bytes_per_comp == 0) {
        return marshalArray<GLfloat>(cpu, pixels, len / 4, allowLinearMemory);
    } else if (bytes_per_comp == 1) {
        if (isSigned) {
            return marshalArray<GLbyte>(cpu, pixels, len, allowLinearMemory);
        } else {
            return marshalArray<GLubyte>(cpu, pixels, len, allowLinearMemory);
        }
    } else if (bytes_per_comp == 2) {
        if (isSigned) {
            return marshalArray<GLshort>(cpu, pixels, len / 2, allowLinearMemory);
        } else {
            return marshalArray<GLushort>(cpu, pixels, len / 2, allowLinearMemory);
        }
    } else if (bytes_per_comp == 4) {
        if (isSigned) {
            return marshalArray<GLint>(cpu, pixels, len / 4, allowLinearMemory);
        } else {
            return marshalArray<GLuint>(cpu, pixels, len / 4, allowLinearMemory);
        }
    }
    kpanic_fmt("glcommongl.c marshalPixels unknown bytes_per_comp %d", bytes_per_comp);
    return nullptr;
}

const GLvoid* marshalPixels(CPU* cpu, U32 dimensions, GLsizei width, GLsizei height, GLsizei depth, GLenum format, GLenum type, U32 pixels, U32 xoffset, U32 yoffset, U32 level, U32 zoffset) {
    if (!pixels) {
        return nullptr;
    }
    int bytes_per_comp = 0;
    int isSigned = 0;
    U32 len = getPixelsLen(true, dimensions, width, height, depth, format, type, bytes_per_comp, isSigned);
    return marshalPixels(cpu, bytes_per_comp, isSigned, pixels, len);
}

void marshalBackPixels(CPU* cpu, int bytes_per_comp, int isSigned, U32 address, GLvoid* pixels, U32 len) {
    if (bytes_per_comp == 0) {
        marshalBackArray<GLfloat>(cpu, (GLfloat*)pixels, address, len / 4);
    } else if (bytes_per_comp == 1) {
        if (isSigned) {
            marshalBackArray<GLbyte>(cpu, (GLbyte*)pixels, address, len);
        } else {
            marshalBackArray<GLubyte>(cpu, (GLubyte*)pixels, address, len);
        }
    } else if (bytes_per_comp == 2) {
        if (isSigned) {
            marshalBackArray<GLshort>(cpu, (GLshort*)pixels, address, len / 2);
        } else {
            marshalBackArray<GLushort>(cpu, (GLushort*)pixels, address, len / 2);
        }
    } else if (bytes_per_comp == 4) {
        if (isSigned) {
            marshalBackArray<GLint>(cpu, (GLint*)pixels, address, len / 4);
        } else {
            marshalBackArray<GLuint>(cpu, (GLuint*)pixels, address, len / 4);
        }
    } else {
        kpanic_fmt("glcommongl.c marshalBackPixels unknown bytes_per_comp %d", bytes_per_comp);
    }
}

MarshalReadWritePackedPixels::~MarshalReadWritePackedPixels() {
    if (buffer) {
        marshalBackPixels(cpu, bytes_per_comp, isSigned, pixels, buffer, len);
    }
}

GLvoid* MarshalReadWritePackedPixels::getPtr() {
    if (packed) {
        return (GLvoid*)(uintptr_t)(pixels);
    }
    if (!buffer) {
        len = getPixelsLen(false, dimensions, width, height, depth, format, type, bytes_per_comp, isSigned);
        if (!len) {
            return (GLvoid*)(U64)pixels;
        }
        if (pixels) {
            if (U8* linear = cpu->memory->getLinearRamPtr(pixels, len, true)) {
                return linear;
            }
        }
        U32 page = pixels >> K_PAGE_SHIFT;
        U32 pageStop = (pixels + len - 1) >> K_PAGE_SHIFT;
        if (page == pageStop && cpu->memory->canRead(page) && cpu->memory->canWrite(page)) {
            return (GLvoid*)cpu->memory->getRamPtr(pixels, len, true);
        }
        buffer = (void*)marshalPixels(cpu, bytes_per_comp, isSigned, pixels, len, false);
    }
    return buffer;
}

U32 marshalBackp(CPU* cpu, GLvoid* buffer, U32 size) { 
    if (size == 0) {
        kpanic("bad OpenGL marshalBackp");
    }
    kpanic("need to implement marshalBackp");
    return 0;
}

class GlMappedBuffer {
public:
    GlMappedBuffer(U32 bufferedAddress, U32 size) : bufferedAddress(bufferedAddress), size(size) {}
    U32 bufferedAddress = 0;
    U32 size = 0;
};

U32 getMappedBufferAddress(CPU* cpu, GLenum target, GLvoid* buffer, U32 size) {
    if (!buffer) {
        return 0;
    }
    KProcess* process = cpu->thread->process.get();
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(process->glMappedBuffersMutex);
    std::shared_ptr<GlMappedBuffer> t = process->glMappedBuffers.get(buffer);
    if (t) {
        // A range mapping may be smaller than GL_BUFFER_SIZE.
        return t->bufferedAddress;
    } else {
        kwarn("glGetBufferPointerv failed to return mapped buffer");
    }
    return 0;
}

U32 mapBufferRange(CPU* cpu, GLenum target, GLvoid* buffer, U32 offset, U32 size) {
    if (!buffer || !size) {
        return 0;
    }
    KProcess* process = cpu->thread->process.get();
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(process->glMappedBuffersMutex);
    std::shared_ptr<GlMappedBuffer> previous = process->glMappedBuffers.get(buffer);
    if (previous) {
        // A deleted buffer can leave a mapping whose native address is reused.
        cpu->memory->unmapNativeMemory(previous->bufferedAddress, previous->size);
        process->glMappedBuffers.remove(buffer);
    }
    U32 result = cpu->memory->mapNativeMemory(buffer, size);
    if (result) {
        process->glMappedBuffers.set(buffer, std::make_shared<GlMappedBuffer>(result, size));
    }
    return result;
}

void unmapBuffer(CPU* cpu, GLenum target) {
    // Query the buffer currently bound to the target, before the driver unmaps it.
    // Several buffers can be mapped through one target at the same time.
    void* buffer = nullptr;
    if (ext_glGetBufferPointerv) {
        GL_FUNC(ext_glGetBufferPointerv)(target, GL_BUFFER_MAP_POINTER, &buffer);
    } else if (ext_glGetBufferPointervARB) {
        GL_FUNC(ext_glGetBufferPointervARB)(target, GL_BUFFER_MAP_POINTER, &buffer);
    }
    if (!buffer) {
        return;
    }
    KProcess* process = cpu->thread->process.get();
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(process->glMappedBuffersMutex);
    std::shared_ptr<GlMappedBuffer> t = process->glMappedBuffers.get(buffer);
    if (t) {
        cpu->memory->unmapNativeMemory(t->bufferedAddress, t->size);
        process->glMappedBuffers.remove(buffer);
    }
}

static U32 nextSyncId = 0;
static BHashTable<U32, GLsync> getGLSync;
static BHashTable<GLsync, U32> getGLSyncId;
static BOXEDWINE_MUTEX glSyncMutex;

U32 marshalBackSync(CPU* cpu, GLsync sync) {
#ifdef BOXEDWINE_64
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(glSyncMutex);
    U32 result = 0;
    if (getGLSyncId.get(sync, result)) {
        return result;
    }
    nextSyncId++;
    getGLSync.set(nextSyncId, sync);
    getGLSyncId.set(sync, nextSyncId);
    return nextSyncId;
#else
    return (U32)sync;
#endif
}

GLsync marshalSync(CPU* cpu, U32 sync, bool done) {
#ifdef BOXEDWINE_64
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(glSyncMutex);
    GLsync result = getGLSync.get(sync);
    if (result && done) {
        getGLSync.remove(sync);
        getGLSyncId.remove(result);
    }
    return result;
#else
    return (GLsync)sync;
#endif
}

static U32 nextVoidPtrId = 0;
static BHashTable<U32, void*> getVoidPtr;
static BHashTable<void*, U32> getVoidPtrId;
static BOXEDWINE_MUTEX voidPtrMutex;

U32 marshalBackVoidPtr(CPU* cpu, void* ptr) {
#ifdef BOXEDWINE_64
    if (!ptr) {
        return 0;
    }
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(voidPtrMutex);
    U32 result = 0;
    if (getVoidPtrId.get(ptr, result)) {
        return result;
    }
    nextVoidPtrId++;
    getVoidPtr.set(nextVoidPtrId, ptr);
    getVoidPtrId.set(ptr, nextVoidPtrId);
    return nextVoidPtrId;
#else
    return (U32)ptr;
#endif
}

void* marshalVoidPtr(CPU* cpu, U32 ptr, bool done) {
#ifdef BOXEDWINE_64
    if (!ptr) {
        return nullptr;
    }
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(voidPtrMutex);
    void* result = getVoidPtr.get(ptr);
    if (result && done) {
        getVoidPtr.remove(ptr);
        getVoidPtrId.remove(result);
    }
    return result;
#else
    return (void*)ptr;
#endif
}

static GLvoid** pointerArrayBuffer;
static U32 pointerArrayBufferLen;

static GLvoid** ensurePointerArrayBuffer(U32 count) {
    if (pointerArrayBuffer && pointerArrayBufferLen < count) {
        delete[] pointerArrayBuffer;
        pointerArrayBuffer = nullptr;
    }
    if (!pointerArrayBuffer) {
        pointerArrayBuffer = new GLvoid * [count];
        pointerArrayBufferLen = count;
    }
    return pointerArrayBuffer;
}

static GLvoid* marshalPointerArrayEntry(CPU* cpu, U32 address, U32 bytes, bool offsetsOnly) {
    if (!address) {
        return nullptr;
    }
    if (offsetsOnly || address < 0x10000) {
        return (GLvoid*)(uintptr_t)address;
    }
    if (bytes) {
        return (GLvoid*)marshalArray<GLubyte>(cpu, address, bytes);
    }
    return (GLvoid*)cpu->memory->getRamPtr(address, 0, false);
}

const GLvoid** marshalPointerArrayByCount(CPU* cpu, U32 buffer, U32 count, U32 counts, U32 bytesPerCount, bool offsetsOnly) {
    if (!buffer) {
        return nullptr;
    }

    GLvoid** result = ensurePointerArrayBuffer(count);
    for (U32 i = 0; i < count; i++) {
        U32 address = cpu->memory->readd(buffer + i * 4);
        U32 len = 0;
        if (counts) {
            S32 entryCount = (S32)cpu->memory->readd(counts + i * 4);
            if (entryCount > 0) {
                len = (U32)entryCount * bytesPerCount;
            }
        }
        result[i] = marshalPointerArrayEntry(cpu, address, len, offsetsOnly);
    }
    return (const GLvoid**)result;
}

const GLvoid** marshalPointerArrayBySize(CPU* cpu, U32 buffer, U32 count, U32 sizes) {
    if (!buffer) {
        return nullptr;
    }

    GLvoid** result = ensurePointerArrayBuffer(count);
    for (U32 i = 0; i < count; i++) {
        U32 address = cpu->memory->readd(buffer + i * 4);
        U32 len = 0;
        if (sizes) {
            S32 size = (S32)cpu->memory->readd(sizes + i * 4);
            if (size > 0) {
                len = (U32)size;
            }
        }
        result[i] = marshalPointerArrayEntry(cpu, address, len, false);
    }
    return (const GLvoid**)result;
}

const GLvoid** marshalPointerArrayFixedSize(CPU* cpu, U32 buffer, U32 count, U32 bytes) {
    if (!buffer) {
        return nullptr;
    }

    GLvoid** result = ensurePointerArrayBuffer(count);
    for (U32 i = 0; i < count; i++) {
        result[i] = marshalPointerArrayEntry(cpu, cpu->memory->readd(buffer + i * 4), bytes, false);
    }
    return (const GLvoid**)result;
}

void* marshalunhandled(const char* func, const char* param, CPU* cpu, U32 address) {
    klog_fmt("%s parameter in OpenGL function, %s, was not marshalled", func, param);
    return nullptr;
}

/*
typedef  struct {
    uint  count;
    uint  primCount;
    uint  first;
    uint  baseInstance;
} DrawArraysIndirectCommand;

typedef struct {
    GLuint   index;
    GLuint   reserved;
    GLuint64 address;
    GLuint64 length;
} BindlessPtrNV;

typedef struct {
    DrawArraysIndirectCommand   cmd;
    GLuint                      reserved;
    BindlessPtrNV               vertexBuffers[];
} DrawArraysIndirectBindlessCommandNV;
*/

void* marshalDrawArraysIndirectBindlessCommandNV(CPU* cpu, U32 address, U32 count, U32 stride, U32 vertexCount) {
    //U32 size = 20 + 24*vertexCount;

    kpanic("DrawArraysIndirectBindlessCommandNV was not marshalled");
    return nullptr;
}

#ifndef DISABLE_GL_EXTENSIONS
const GLvoid* marshalGetConvolutionFilter(CPU* cpu, U32 target, U32 format, U32 type, U32 image) {
    GLint width = 0;
    GLint height = 0;
    //U32 len = 0;

    if (PIXEL_PACK_BUFFER())
        return (GLubyte*)(uintptr_t)image;
    if (ext_glGetConvolutionParameteriv) {
        ext_glGetConvolutionParameteriv(target, GL_CONVOLUTION_WIDTH, &width);
        ext_glGetConvolutionParameteriv(target, GL_CONVOLUTION_HEIGHT, &height);
    }
    return marshalType(cpu, type, components_in_format(format)*width*height, image);
}
#endif

GLint marshalGet(GLenum param) {
    GLint result = 0;
    GL_FUNC(pglGetIntegerv)(param, &result);
    return result;
}

GLboolean PIXEL_PACK_BUFFER() {
    return marshalGet(GL_PIXEL_PACK_BUFFER_BINDING)!=0;
}

GLboolean ARRAY_BUFFER() {
    return marshalGet(GL_ARRAY_BUFFER_BINDING)!=0;
}

GLboolean RESULT_BUFFER() {
    return marshalGet(GL_QUERY_BUFFER_BINDING) != 0;
}

GLboolean ELEMENT_ARRAY_BUFFER() {
    return marshalGet(GL_ELEMENT_ARRAY_BUFFER_BINDING)!=0;
}

GLboolean PIXEL_UNPACK_BUFFER() {
    return marshalGet(GL_PIXEL_UNPACK_BUFFER_BINDING)!=0;
}

const char* glcommon_glLightv_print_name(GLenum e) {
    thread_local static BString buffer; // static so that c_str can be returned
    if (e >= GL_LIGHT0 && e < GL_LIGHT0 + GL_MAX_LIGHTS) {
        buffer = "GL_LIGHT" + BString::valueOf(e - GL_LIGHT0);
    }
    else {
        buffer = BString::valueOf(e);
    }
    return buffer.c_str();
}

const char* glcommon_glLightv_print_buffer(GLenum e, const GLfloat* buffer) {
    thread_local static char tmp[64]; // static so that it can be returned

    switch (e) {
    case GL_SPOT_EXPONENT:
    case GL_SPOT_CUTOFF:
    case GL_CONSTANT_ATTENUATION:
    case GL_LINEAR_ATTENUATION:
    case GL_QUADRATIC_ATTENUATION:
        snprintf(tmp, sizeof(tmp), "%0.2f", buffer[0]);
        return tmp;
    case GL_SPOT_DIRECTION:
        snprintf(tmp, sizeof(tmp), "{%0.2f,%0.2f,%0.2f}", buffer[0], buffer[1], buffer[2]);
        return tmp;
    case GL_AMBIENT:
    case GL_DIFFUSE:
    case GL_SPECULAR:
    case GL_POSITION:
        snprintf(tmp, sizeof(tmp), "{%0.2f,%0.2f,%0.2f,%0.2f}", buffer[0], buffer[1], buffer[2], buffer[3]);
        return tmp;
    default:
        return "Unknown";
    }
}

const char* glcommon_glLightv_print_pname(GLenum e)
{
    switch (e) {
    case GL_SPOT_EXPONENT: return "GL_SPOT_EXPONENT";
    case GL_SPOT_CUTOFF: return "GL_SPOT_CUTOFF";
    case GL_CONSTANT_ATTENUATION: return "GL_CONSTANT_ATTENUATION";
    case GL_LINEAR_ATTENUATION: return "GL_LINEAR_ATTENUATION";
    case GL_QUADRATIC_ATTENUATION: return "GL_QUADRATIC_ATTENUATION";
    case GL_SPOT_DIRECTION: return "GL_SPOT_DIRECTION";
    case GL_AMBIENT: return "GL_AMBIENT";
    case GL_DIFFUSE: return "GL_DIFFUSE";
    case GL_SPECULAR: return "GL_SPECULAR";
    case GL_POSITION: return "GL_POSITION";
    default: {
        thread_local static BString buffer; // static so it can return c_str
        buffer = BString::valueOf(e);
        return buffer.c_str();
    }
    }
}

const char* glcommon_glClear_mask(GLbitfield mask) {
    thread_local static BString buffer; // static so that it can return c_str
    buffer = "";
    if (mask & GL_COLOR_BUFFER_BIT) {
        mask &= ~GL_COLOR_BUFFER_BIT;
        buffer += "GL_COLOR_BUFFER_BIT";
    }
    if (mask & GL_DEPTH_BUFFER_BIT) {
        mask &= ~GL_DEPTH_BUFFER_BIT;
        if (buffer.length()) {
            buffer += "|";
        }
        buffer += "GL_DEPTH_BUFFER_BIT";
    }
    if (mask & GL_ACCUM_BUFFER_BIT) {
        mask &= ~GL_ACCUM_BUFFER_BIT;
        if (buffer.length()) {
            buffer += "|";
        }
        buffer += "GL_ACCUM_BUFFER_BIT";
    }
    if (mask & GL_STENCIL_BUFFER_BIT) {
        mask &= ~GL_STENCIL_BUFFER_BIT;
        if (buffer.length()) {
            buffer += "|";
        }
        buffer += "GL_STENCIL_BUFFER_BIT";
    }
    if (mask) {
        if (buffer.length()) {
            buffer += "|";
        }
        buffer += BString::valueOf(mask);
    }
    return buffer.c_str();
}

#ifdef BOXEDWINE_GLHANDLE_ARB_POINTER
static GLhandleARB* handleBuffer;
static U32 handleBufferSize;
static BOXEDWINE_MUTEX handleMutex;

U32 marshalHandleToIndex(GLhandleARB h) {
    // Zero is reserved for no object, including UseProgramObjectARB(0).
    if (!h) {
        return 0;
    }
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(handleMutex);
    if (!handleBufferSize) {
        handleBuffer = new GLhandleARB[1024]();
        handleBufferSize = 1024;
    }
    for (U32 i=1;i<handleBufferSize;i++) {
        if (handleBuffer[i]==h) {
            return i;
        }
    }
    for (U32 i=1;i<handleBufferSize;i++) {
        if (handleBuffer[i]==NULL) {
            handleBuffer[i] = h;
            return i;
        }
    }
    GLhandleARB* b = new GLhandleARB[handleBufferSize*2]();
    memcpy(b, handleBuffer, sizeof(GLhandleARB)*handleBufferSize);
    U32 result = handleBufferSize;
    b[result] = h;
    handleBufferSize*=2;
    delete[] handleBuffer;
    handleBuffer = b;
    return result;
}

GLhandleARB marshalIndexToHandle(U32 i) {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(handleMutex);
    if (i && i<handleBufferSize) {
        return handleBuffer[i];
    }
    return NULL;
}

void marshalDeleteHandleIndex(U32 i) {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(handleMutex);
    if (i && i<handleBufferSize) {
        handleBuffer[i] = NULL;
    }
}

GLhandleARB* bufferhandle;
U32 bufferhandle_len;

const GLhandleARB* marshalhandle(CPU* cpu, U32 address, U32 count) {
    if (!address)
        return NULL;
    if (bufferhandle && bufferhandle_len<count) {
        delete[] bufferhandle;
        bufferhandle=NULL;
    }
    if (!bufferhandle) {
        bufferhandle = new GLhandleARB[count];
        bufferhandle_len = count;
    }
    /*
     // not needed
    for (i=0;i<count;i++) {
        bufferhandle[i] = INDEX_TO_HANDLE(readd(address));
        address+=4;
    }
     */
    return bufferhandle;
}

void marshalBackhandle(CPU* cpu, U32 address, GLhandleARB* buffer, U32 count) {
    U32 i;
    
    for (i=0;i<count;i++) {
        cpu->memory->writed(address, HANDLE_TO_INDEX(buffer[i]));
        address+=4;
    }
}
#else
const GLhandleARB* marshalhandle(CPU* cpu, U32 address, U32 count) {
    return marshalArray<GLhandleARB, 4>(cpu, address, count);
}

void marshalBackhandle(CPU* cpu, U32 address, GLhandleARB* buffer, U32 count) {
    marshalBackArray<GLhandleARB, 4>(cpu, buffer, address, count);
}
#endif

#endif
