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

#ifndef __GL_MARSHAL_H__
#define __GL_MARSHAL_H__

// Native backing on the first page does not imply that later guest pages
// have adjacent backing, or still belong to the same native mapping.
inline U8* getGlContiguousMemory(CPU* cpu, U32 address, U32 size, bool write = false, bool allowLinearMemory = true) {
    if (allowLinearMemory) {
        if (U8* linear = cpu->memory->getLinearRamPtr(address, size, write)) {
            return linear;
        }
    }
    U8* first = cpu->memory->getRamPtr(address, 1, write);
    U64 offset = K_PAGE_SIZE - (address & K_PAGE_MASK);
    while (offset < size) {
        if ((uintptr_t)cpu->memory->getRamPtr(address + (U32)offset, 1, write) != (uintptr_t)first + offset) {
            return nullptr;
        }
        offset += K_PAGE_SIZE;
    }
    return first;
}
   
template <typename T, U32 writeSize = sizeof(T)>
void marshalBackArray(CPU* cpu, T* buffer, U32 address, U32 count) {
    if (address) {
        if constexpr (writeSize == sizeof(T)) {
            U64 bytes = (U64)count * sizeof(T);
            if (bytes <= 0xffffffffULL) {
                if (U8* linear = cpu->memory->getLinearRamPtr(address, (U32)bytes, true)) {
                    if (linear != (U8*)buffer) ::memcpy(linear, buffer, (size_t)bytes);
                    return;
                }
            }
        }
        if constexpr (std::is_same_v<GLfloat, T>) {
            int2Float f2i;
            for (U32 i = 0; i < count; i++) {
                f2i.f = buffer[i];
                cpu->memory->writed(address, f2i.i);
                address += 4;
            }
        } else if constexpr (std::is_same_v<GLdouble, T>) {
            long2Double d2l;
            for (U32 i = 0; i < count; i++) {
                d2l.d = buffer[i];
                cpu->memory->writeq(address, d2l.l);
                address += 8;
            }
        } else if constexpr (writeSize == 1) {
            cpu->memory->memcpy(address, buffer, count);
        } else {
            for (U32 i = 0; i < count; i++) {
                if constexpr (writeSize == 4) {
                    if constexpr (sizeof(T) == 8) {
                        if ((U64)(buffer[i]) & 0xFFFFFFFF00000000) {
                            kpanic("oops");
                        }
                        cpu->memory->writed(address, (U32)(U64)buffer[i]);
                    } else {
                        cpu->memory->writed(address, buffer[i]);
                    }
                    
                    address += 4;
                } else if constexpr (writeSize == 2) {
                    cpu->memory->writew(address, buffer[i]);
                    address += 2;
                } else if constexpr (writeSize == 8) {                    
                    cpu->memory->writeq(address, buffer[i]);
                    address += 8;
                }
            }
        }
    }
}

template <typename T, U32 readSize = sizeof(T)>
const T* marshalArray(CPU* cpu, U32 address, U32 count, bool allowLinearMemory = true) {
    thread_local static T** buffer;
    thread_local static U32* bufferLen;
    thread_local static U32 indexCount;

    U32 index = cpu->thread->marshalIndex++;
    if (!address) {
        return nullptr;
    }
    if (!count) {
        return (T*)(U64)address;
    }
    // A direct pointer is valid only when guest and host element layouts match.
    // In particular, GLintptr/GLsizeiptr arrays need widening on 64-bit hosts.
    if constexpr (readSize == sizeof(T)) {
        U32 len = count * sizeof(T);
        if (allowLinearMemory && (U64)count * sizeof(T) <= 0xffffffffULL) {
            if (U8* linear = cpu->memory->getLinearRamPtr(address, len, false)) {
                return (T*)linear;
            }
        }
        U32 page = address >> K_PAGE_SHIFT;
        U32 pageStop = (address + len - 1) >> K_PAGE_SHIFT;
        if (page == pageStop && cpu->memory->canRead(page)) {
            return (T*)cpu->memory->getRamPtr(address, len, false);
        }
        if (cpu->memory->isPageNative(page)) {
            if (U8* contiguous = getGlContiguousMemory(cpu, address, len, false, allowLinearMemory)) {
                return (T*)contiguous;
            }
        }
    }
    if (!buffer) {
        buffer = new T * [index + 1];
        memset(buffer, 0, sizeof(T*) * (index + 1));
        bufferLen = new U32[index + 1];
        memset(bufferLen, 0, sizeof(U32) * (index + 1));
        indexCount = index + 1;
    }
    if (index >= indexCount) {
        T** newBuffer = new T * [index + 1];
        U32* newBufferLen = new U32[index + 1];
        memset(newBuffer, 0, sizeof(T*) * (index + 1));
        memcpy(newBuffer, buffer, sizeof(T*) * indexCount);
        memset(newBufferLen, 0, sizeof(U32) * (index + 1));
        memcpy(newBufferLen, bufferLen, sizeof(U32) * indexCount);
        delete[] buffer;
        delete[] bufferLen;
        buffer = newBuffer;
        bufferLen = newBufferLen;
        indexCount = index + 1;
    }
    if (buffer[index] && bufferLen[index] < count) {
        delete[] buffer[index];
        buffer[index] = nullptr;
    }
    if (!buffer[index]) {
        buffer[index] = new T[count];
        bufferLen[index] = count;
    }
    if constexpr (std::is_same_v<GLfloat, T>) {
        int2Float i2f;
        for (U32 i = 0; i < count; i++) {
            i2f.i = cpu->memory->readd(address);
            buffer[index][i] = i2f.f;
            address += 4;
        }
    } else if constexpr (std::is_same_v<GLdouble, T>) {
        long2Double l2d;
        for (U32 i = 0; i < count; i++) {
            l2d.l = cpu->memory->readq(address);
            buffer[index][i] = l2d.d;
            address += 8;
        }
    } else if constexpr (readSize == 1) {
        cpu->memory->memcpy(buffer[index], address, count);
    } else {
        for (U32 i = 0; i < count; i++) {
            if constexpr (readSize == 4) {
                if constexpr (std::is_integral_v<T> && std::is_signed_v<T>)
                    buffer[index][i] = (T)(S32)cpu->memory->readd(address);
                else
                    buffer[index][i] = (T)cpu->memory->readd(address);
                address += 4;
            } else if constexpr (readSize == 2) {
                buffer[index][i] = cpu->memory->readw(address);
                address += 2;
            } else if constexpr (readSize == 8) {
                buffer[index][i] = cpu->memory->readq(address);
                address += 8;
            } else {
                kpanic("oops");
            }
        }
    }
    return buffer[index];
}

template <typename T>
class MarshalReadWrite {
    CPU* cpu = nullptr;
    U32 address = 0;
    U32 count = 0;
    T* buffer = nullptr;
public:
    MarshalReadWrite(CPU* cpu, U32 address, U32 count) : cpu(cpu), address(address), count(count) {
    }
    ~MarshalReadWrite() {
        if (buffer) {
            marshalBackArray<T>(cpu, buffer, address, count);
        }
    }
    T* getPtr() {
        if (!buffer) {
            U32 len = count * sizeof(T);
            if (address && (U64)count * sizeof(T) <= 0xffffffffULL) {
                if (U8* linear = cpu->memory->getLinearRamPtr(address, len, true)) {
                    return (T*)linear;
                }
            }
            U32 page = address >> K_PAGE_SHIFT;
            U32 pageStop = (address + len - 1) >> K_PAGE_SHIFT;
            if (page == pageStop && cpu->memory->canRead(page) && cpu->memory->canWrite(page)) {
                return (T*)cpu->memory->getRamPtr(address, len, true);
            }
            if (cpu->memory->isPageNative(page)) {
                if (U8* contiguous = getGlContiguousMemory(cpu, address, len, true)) {
                    return (T*)contiguous;
                }
            }
            // A read-only linear alias is not a writable fallback.
            buffer = (T*)marshalArray<T>(cpu, address, count, false);
        }
        return buffer;
    }
};

class MarshalReadWriteType {
    CPU* cpu = nullptr;
    U32 address = 0;
    U32 count = 0;
    U32 type = 0;
    GLvoid* buffer = nullptr;
public:
    MarshalReadWriteType(CPU* cpu, U32 type, U32 address, U32 count) : cpu(cpu), address(address), count(count), type(type) {
    }
    ~MarshalReadWriteType();
    GLvoid* getPtr();
};

template <typename T>
const T** marshalszArray(CPU* cpu, U32 count, U32 address, U32 addressLengths) {
    thread_local static T** bufferszArray;
    thread_local static U32 bufferszArray_len;

    if (!bufferszArray || bufferszArray_len < count) {
        if (bufferszArray) {
            delete[] bufferszArray;
        }
        bufferszArray = new T * [count];
        bufferszArray_len = count;
    }
    for (U32 i = 0; i < count; i++) {
        S32 len = -1;
        U32 strAddress = cpu->memory->readd(address + i * 4);
        if (addressLengths) {
            len = (S32)cpu->memory->readd(addressLengths + i * 4);
        }
        if (len < 0) {
            if (sizeof(T) != 1) {
                kpanic("marshalszArray sizeof(GLchar)!=1");
            }
            len = cpu->memory->strlen(strAddress);
        }
        bufferszArray[i] = (GLchar*)marshalArray<GLchar>(cpu, strAddress, len + 1);
    }
    return (const T**)bufferszArray;
}

inline const GLchar* marshalsz(CPU* cpu, U32 address) {
    return marshalArray<GLchar>(cpu, address, cpu->memory->strlen(address) + 1);
}

// type can be GL_UNSIGNED_BYTE, GL_BYTE, GL_2_BYTES, GL_UNSIGNED_SHORT, GL_SHORT, GL_3_BYTES, 
// GL_4_BYTES, GL_FLOAT, GL_UNSIGNED_INT, GL_INT
//
// base on the type, the correct marshal function will be called
const GLvoid* marshalType(CPU* cpu, U32 type, U32 count, U32 address, bool allowLinearMemory = true);

// will call the correct marshal function based on the type the count passed to the marshal
// function will be set to the correct number to include all the data for a single pixel for the format
const GLvoid* marshalPixel(CPU* cpu, GLenum format, GLenum type, U32 pixel);

// Used by glBitmap, glDrawPixels, glTexImage1D, glTexImage2D, glTexSubImage1D, glTexSubImage2D
//
// This will take into account packing, like GL_UNPACK_ROW_LENGTH, GL_UNPACK_SKIP_PIXELS, GL_UNPACK_SKIP_ROWS,
// GL_UNPACK_ALIGNMENT, GL_PACK_SKIP_IMAGES
const GLvoid* marshalPixels(CPU* cpu, U32 dimensions, GLsizei width, GLsizei height, GLsizei depth, GLenum format, GLenum type,  U32 pixels, U32 xoffset=0, U32 yoffset=0, U32 level=0, U32 zoffset=0);

void updateVertexPointers(CPU* cpu, U32 count);
void marshalArrayElement(CPU* cpu, GLint i);
void syncClientActiveTextureFromHost(CPU* cpu);
OpenGLVetexPointer* getCurrentTexCoordPointer(CPU* cpu);
GLvoid* marshalVetextPointer(CPU* cpu, GLuint index, GLboolean normalized, GLint size, GLenum type, GLsizei stride, U32 ptr, bool isVertexAttrib);
GLvoid* marshalVertexAttribPointerNV(CPU* cpu, GLuint index, GLint size, GLenum type, GLsizei stride, U32 ptr);
U32 marshalBackVertexAttribPointer(CPU* cpu, GLuint index, GLvoid* ptr, bool nv=false);
GLvoid* marshalNormalPointer(CPU* cpu, GLenum type, GLsizei stride, U32 ptr);
GLvoid* marshalColorPointer(CPU* cpu, GLint size, GLenum type, GLsizei stride, U32 ptr);
GLvoid* marshalIndexPointer(CPU* cpu,  GLenum type, GLsizei stride, U32 ptr);
GLvoid* marshalTexCoordPointer(CPU* cpu, GLint size, GLenum type, GLsizei stride, U32 ptr);
GLvoid* marshalMultiTexCoordPointerEXT(CPU* cpu, GLenum texunit, GLint size, GLenum type, GLsizei stride, U32 ptr);
GLvoid* marshalMultiTexCoordPointerSGIS(CPU* cpu, GLenum target, GLint size, GLenum type, GLsizei stride, U32 ptr);
GLvoid* marshalEdgeFlagPointer(CPU* cpu, GLsizei stride, U32 ptr);
const GLboolean* marshalEdgeFlagPointerEXT(CPU* cpu, GLsizei stride, GLsizei count, U32 ptr);
GLvoid* marshalElementPointerAPPLE(CPU* cpu, GLenum type, U32 ptr);
GLvoid* marshalElementPointerATI(CPU* cpu, GLenum type, U32 ptr);
GLvoid* marshalVariantPointerEXT(CPU* cpu, GLuint id, GLenum type, GLuint stride, U32 ptr);
GLvoid* marshalMatrixIndexPointerARB(CPU* cpu, GLint size, GLenum type, GLsizei stride, U32 ptr);
GLvoid* marshalVertexWeightPointerEXT(CPU* cpu, GLint size, GLenum type, GLsizei stride, U32 ptr);
GLvoid* marshalWeightPointerARB(CPU* cpu, GLint size, GLenum type, GLsizei stride, U32 ptr);
void updateElementPointerAPPLE(CPU* cpu, U32 count);
void updateElementPointerATI(CPU* cpu, U32 count);
GLvoid* marshalSecondaryColorPointer(CPU* cpu, GLint size, GLenum type, GLsizei stride, U32 ptr);
GLvoid* marshalSecondaryColorPointerEXT(CPU* cpu, GLint size, GLenum type, GLsizei stride, U32 ptr);
GLvoid* marshalFogPointer(CPU* cpu, GLenum type, GLsizei stride, U32 ptr);
GLvoid* marshalFogPointerEXT(CPU* cpu, GLenum type, GLsizei stride, U32 ptr);
GLvoid* marshalTangentPointerEXT(CPU* cpu, GLenum type, GLsizei stride, U32 ptr);
const GLvoid* marshalInterleavedPointer(CPU* cpu, GLenum format, GLsizei stride, U32 ptr);

U32 getDataSize(GLenum type);
U32 getMarshalParamCount(GLenum pname);
U32 marshalGetColorTableWidth(U32 target);
U32 marshalGetColorTableWidthEXT(U32 target);
U32 marshalGetColorTableWidthSGI(U32 target);
U32 marshalGetCompressedImageSize(GLenum target, GLint level);
U32 marshalGetCompressedImageSizeARB(GLenum target, GLint level);
U32 marshalGetCompressedMultiImageSizeEXT(GLenum texunit, GLenum target, GLint level);
U32 marshalGetCompressedTextureSizeEXT(GLuint texture, GLenum target, GLint lod);
U32 marshalGetConvolutionWidth(U32 target);
U32 marshalGetConvolutionHeight(U32 target);
U32 marshalGetUniformElementCount(GLuint program, GLint location);
U32 marshalGetUniformElementCountARB(GLhandleARB program, GLint location);
GLint components_in_format(GLenum format );
GLsizei marshalHistogramWidth(GLenum target);

inline const GLintptr* marshalip(CPU* cpu, U32 address, U32 count) {
    return marshalArray<GLintptr, 4>(cpu, address, count);
}

inline const GLsizeiptr* marshalsip(CPU* cpu, U32 address, U32 count) {
    return marshalArray<GLsizeiptr, 4>(cpu, address, count);
}

// GLhandleARB is a U32 on Win32, but on Mac it is a void*
const GLhandleARB* marshalhandle(CPU* cpu, U32 address, U32 count);
void marshalBackhandle(CPU* cpu, U32 address, GLhandleARB* buffer, U32 count);

GLsync marshalSync(CPU* cpu, U32 sync, bool done=false);
U32 marshalBackSync(CPU* cpu, GLsync sync);
void* marshalVoidPtr(CPU* cpu, U32 ptr, bool done=false);
U32 marshalBackVoidPtr(CPU* cpu, void* ptr);

U32 marshalBackp(CPU* cpu, GLvoid* buffer, U32 size);
U32 mapBufferRange(CPU* cpu, GLenum target, GLvoid* buffer, U32 offset, U32 size);
void flushBufferRange(CPU* cpu, GLenum target, U32 offset, U32 size);
void unmapBuffer(CPU* cpu, GLenum target);
U32 getMappedBufferAddress(CPU* cpu, GLenum target, GLvoid* buffer, U32 size);

const GLvoid** marshalPointerArrayByCount(CPU* cpu, U32 buffer, U32 count, U32 counts, U32 bytesPerCount, bool offsetsOnly=false);
const GLvoid** marshalPointerArrayBySize(CPU* cpu, U32 buffer, U32 count, U32 sizes);
const GLvoid** marshalPointerArrayFixedSize(CPU* cpu, U32 buffer, U32 count, U32 bytes);

void* marshalDrawArraysIndirectBindlessCommandNV(CPU* cpu, U32 address, U32 count, U32 stride, U32 vertexCount);

void* marshalunhandled(const char* func, const char* param, CPU* cpu, U32 address);

// These functions help calculate the count that will be passed to various marshal function
int getSize(GLenum pname);
GLsizei floatPerTransformList(GLenum transformType);
U32 marshalGetActiveAtomicCountersCount(U32 program, U32 bufferIndex);
U32 marshalGetCompatibleSubroutinesCount(U32 program, U32 shadertype, U32 index);
U32 marshalGetUniformBlockActiveUnformsCount(U32 program, U32 uniformBlockIndex);
int glcommon_glLightv_size(GLenum e);
int glcommon_glLightModelv_size(GLenum e);
int glcommon_glMaterialv_size(GLenum e);
U32 getMap1Count(GLenum target);
U32 getMap2Count(GLenum target);
GLint glcommon_glGetPixelMap_size(GLenum map);
GLint get_bytes_per_pixel(GLenum format, GLenum type);
GLint marshalGet(GLenum param);
// glGetIntegerv for GL_PACK_* and GL_UNPACK_* settings, without a browser round trip on WebGL.
void getPixelStore(GLenum pname, GLint* value);
GLboolean PIXEL_PACK_BUFFER();
GLboolean ARRAY_BUFFER();
GLboolean RESULT_BUFFER();
GLboolean ELEMENT_ARRAY_BUFFER();
GLboolean PIXEL_UNPACK_BUFFER();
void OPENGL_CALL_TYPE debugMessageCallback(GLenum source, GLenum type, GLuint id, GLenum severity, GLsizei length, const GLchar *message, const void *userParam);

#ifdef BOXEDWINE_GLHANDLE_ARB_POINTER
U32 marshalHandleToIndex(GLhandleARB h);
GLhandleARB marshalIndexToHandle(U32 i);
void marshalDeleteHandleIndex(U32 i);

#define HANDLE_TO_INDEX(h) marshalHandleToIndex(h)
#define INDEX_TO_HANDLE(i) marshalIndexToHandle(i)
#define DELETE_HANDLE_INDEX(i) marshalDeleteHandleIndex(i)
#else
#define HANDLE_TO_INDEX(h) h
#define INDEX_TO_HANDLE(i) i
#define DELETE_HANDLE_INDEX(i)
#endif

// logging
const char* glcommon_glLightv_print_pname(GLenum e);
const char* glcommon_glLightv_print_buffer(GLenum e, const GLfloat* buffer);
const char* glcommon_glLightv_print_name(GLenum e);
const char* glcommon_glClear_mask(GLbitfield mask);

template <typename T>
class MarshalReadWritePacked {
    CPU* cpu = nullptr;
    U32 address = 0;
    U32 count = 0;
    T* buffer = nullptr;
    bool packed = false;
    std::function<U32()> fnGetCount;
public:
    MarshalReadWritePacked(CPU* cpu, U32 address, U32 count) : cpu(cpu), address(address), count(count) {
        packed = PIXEL_PACK_BUFFER();
    }
    MarshalReadWritePacked(CPU* cpu, U32 address, std::function<U32()> fnGetCount) : cpu(cpu), address(address), fnGetCount(fnGetCount) {
        packed = PIXEL_PACK_BUFFER();
    }
    ~MarshalReadWritePacked() {
        if (buffer) {
            marshalBackArray<T>(cpu, buffer, address, count);
        }
    }
    bool isPacked() {
        return packed;
    }
    bool getCount() {
        if (fnGetCount) {
            count = fnGetCount();
            fnGetCount = nullptr;
        }
        return count;
    }
    T* getPtr() {
        if (packed) {
            return (T*)(uintptr_t)(address);
        }
        if (!buffer) {
            if (fnGetCount) {
                count = fnGetCount();
                fnGetCount = nullptr;
            }
            if (count) {
                U32 len = count * sizeof(T);
                if (address && (U64)count * sizeof(T) <= 0xffffffffULL) {
                    if (U8* linear = cpu->memory->getLinearRamPtr(address, len, true)) {
                        return (T*)linear;
                    }
                }
                U32 page = address >> K_PAGE_SHIFT;
                U32 pageStop = (address + len - 1) >> K_PAGE_SHIFT;
                if (page == pageStop && cpu->memory->canRead(page) && cpu->memory->canWrite(page)) {
                    return (T*)cpu->memory->getRamPtr(address, len, true);
                }
            }
            buffer = (T*)marshalArray<T>(cpu, address, count, false);
        }
        return buffer;
    }
};

class MarshalReadWritePackedPixels {
    CPU* cpu = nullptr;
    U32 dimensions;
    GLsizei width;
    GLsizei height;
    GLsizei depth;
    GLenum format;
    GLenum type;
    U32 pixels;
    GLvoid* buffer = nullptr;
    bool packed = false;
    int bytes_per_comp = 0;
    int isSigned = 0;
    U32 len = 0;
public:
    MarshalReadWritePackedPixels(CPU* cpu, U32 dimensions, GLsizei width, GLsizei height, GLsizei depth, GLenum format, GLenum type, U32 pixels) : cpu(cpu), dimensions(dimensions), width(width), height(height), depth(depth), format(format), type(type), pixels(pixels) {
        packed = PIXEL_PACK_BUFFER();
    }

    ~MarshalReadWritePackedPixels();
    GLvoid* getPtr();
    bool isPacked() const { return packed; }
    // getPtr() computes the CPU span, including pack skips and row padding.
    U32 getByteLength() const { return len; }
};

#endif
