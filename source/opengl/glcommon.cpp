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
#ifdef __EMSCRIPTEN__
#include <GLES2/gl2.h>
#include <emscripten/html5.h>
#include <emscripten/html5_webgl.h>
#include <emscripten.h>
#include "emscriptenGLProcAddress.h"
#endif
#include "knativesystem.h"
#include "glcommon.h"
#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_MULTI_THREADED)
#include <SDL3/SDL.h>
#include <emscripten/html5_webgl.h>
#include <emscripten/threading.h>
#include "../../platform/sdl/sdlcallback.h"
#endif

#undef GL_FUNCTION
#define GL_FUNCTION(func, RET, PARAMS, ARGS, PRE, POST, LOG)
#undef GL_FUNCTION_FMT
#define GL_FUNCTION_FMT(func, RET, PARAMS, ARGS, PRE, POST, LOG)
#undef GL_FUNCTION_CUSTOM
#define GL_FUNCTION_CUSTOM(func, RET, PARAMS)
#undef GL_EXT_FUNCTION
#define GL_EXT_FUNCTION(func, RET, PARAMS) gl##func##_func ext_gl##func;

#include "glfunctions.h"

#include "glMarshal.h"

#ifndef GL_TEXTURE_DEPTH
#define GL_TEXTURE_DEPTH 0x8071
#endif

static BString glExt;

#ifdef __EMSCRIPTEN__
EM_JS(void, boxedwine_get_internalformat_sample_count_js,
    (int target, int internalformat, int bufSize, int params), {
        if (bufSize < 0 || (bufSize > 0 && !params)) {
            GL.recordError(0x0501); // GL_INVALID_VALUE
            return;
        }
        // WebGL exposes the sample list, but not GL_NUM_SAMPLE_COUNTS.
        // Querying that desktop pname directly would generate INVALID_ENUM.
        var samples = GLctx.getInternalformatParameter(target, internalformat, 0x80A9); // GL_SAMPLES
        if (samples !== null && bufSize > 0) {
            HEAP32[params >>> 2] = samples.length;
        }
    });

EM_JS(void, boxedwine_record_element_array_buffer_data_js,
    (int data, int size), {
        if (typeof GLctx === "undefined" || !GLctx || size < 0) {
            return;
        }
        var buffer = GLctx.getParameter(0x8895); // GL_ELEMENT_ARRAY_BUFFER_BINDING
        if (!buffer) {
            return;
        }
        var buffers = Module['boxedwineElementArrayBufferBytes'];
        if (!buffers) {
            buffers = new WeakMap();
            Module['boxedwineElementArrayBufferBytes'] = buffers;
        }
        var bytes = new Uint8Array(size);
        if (data && size) {
            bytes.set(HEAPU8.subarray(data, data + size));
        }
        buffers.set(buffer, bytes);
    });

EM_JS(void, boxedwine_record_element_array_buffer_sub_data_js,
    (int offset, int data, int size), {
        if (typeof GLctx === "undefined" || !GLctx || offset < 0 || size <= 0 || !data) {
            return;
        }
        var buffer = GLctx.getParameter(0x8895); // GL_ELEMENT_ARRAY_BUFFER_BINDING
        var buffers = Module['boxedwineElementArrayBufferBytes'];
        var bytes = buffer && buffers ? buffers.get(buffer) : null;
        if (!bytes || offset + size > bytes.length) {
            return;
        }
        bytes.set(HEAPU8.subarray(data, data + size), offset);
    });

EM_JS(void, boxedwine_record_element_array_buffer_unmap_js,
    (int target), {
        if (target !== 0x8893 || typeof GL === "undefined" ||
            typeof GLctx === "undefined" || !GLctx ||
            typeof emscriptenWebGLGetBufferBinding !== "function") {
            return;
        }
        var binding = emscriptenWebGLGetBufferBinding(target);
        var mapping = GL.mappedBuffers ? GL.mappedBuffers[binding] : null;
        if (!mapping || !mapping.mem || (mapping.access & 0x10)) {
            return;
        }
        var buffer = GL.buffers ? GL.buffers[binding] : null;
        var buffers = Module['boxedwineElementArrayBufferBytes'];
        var bytes = buffer && buffers ? buffers.get(buffer) : null;
        if (!bytes || mapping.offset < 0 || mapping.length < 0 ||
            mapping.offset + mapping.length > bytes.length) {
            return;
        }
        bytes.set(HEAPU8.subarray(mapping.mem,
            mapping.mem + mapping.length), mapping.offset);
    });

EM_JS(int, boxedwine_flush_mapped_buffer_range_js,
    (int target, int offset, int length), {
        if (typeof GL === "undefined" || typeof GLctx === "undefined" ||
            !GLctx || typeof emscriptenWebGLGetBufferBinding !== "function" ||
            typeof emscriptenWebGLValidateMapBufferTarget !== "function") {
            return 0;
        }
        if (!emscriptenWebGLValidateMapBufferTarget(target)) {
            GL.recordError(0x0500); // GL_INVALID_ENUM
            return 1;
        }
        var binding = emscriptenWebGLGetBufferBinding(target);
        var mapping = GL.mappedBuffers ? GL.mappedBuffers[binding] : null;
        if (!mapping || !mapping.mem || !(mapping.access & 0x10)) {
            GL.recordError(0x0502); // GL_INVALID_OPERATION
            return 1;
        }
        if (offset < 0 || length < 0 || offset + length > mapping.length) {
            GL.recordError(0x0501); // GL_INVALID_VALUE
            return 1;
        }

        var sourceStart = mapping.mem + offset;
        // Emscripten's WebGL shim uploads every explicit flush at
        // mapping.offset. Desktop GL defines offset relative to the mapped
        // range, so preserve it in both the GPU upload and element shadow.
        GLctx.bufferSubData(target, mapping.offset + offset,
            HEAPU8.subarray(sourceStart, sourceStart + length));

        if (target === 0x8893 && length > 0) { // GL_ELEMENT_ARRAY_BUFFER
            var buffer = GL.buffers ? GL.buffers[binding] : null;
            var buffers = Module['boxedwineElementArrayBufferBytes'];
            var bytes = buffer && buffers ? buffers.get(buffer) : null;
            var destinationOffset = mapping.offset + offset;
            if (bytes && destinationOffset >= 0 &&
                destinationOffset + length <= bytes.length) {
                bytes.set(HEAPU8.subarray(sourceStart, sourceStart + length),
                    destinationOffset);
            }
        }
        return 1;
    });

EM_JS(double, boxedwine_prepare_element_array_client_draw_js,
    (int type, int offset, int count), {
        Module['boxedwineElementArrayClientVertexCount'] = 0;
        if (typeof GL === "undefined" || typeof GLctx === "undefined" ||
            !GLctx || !GL.currentContext || !GL.currentContext.clientBuffers ||
            !GL.preDrawHandleClientVertexAttribBindings) {
            return -1;
        }

        if (!GL.__boxedwineElementArrayClientFix) {
            GL.__boxedwineElementArrayClientFix = true;
            var originalPreDraw = GL.preDrawHandleClientVertexAttribBindings;
            GL.preDrawHandleClientVertexAttribBindings = function(vertexCount) {
                var pending = Module['boxedwineElementArrayClientVertexCount'] || 0;
                Module['boxedwineElementArrayClientVertexCount'] = 0;
                if (!vertexCount && pending > 0) {
                    vertexCount = pending;
                }
                return originalPreDraw.call(this, vertexCount);
            };
        }

        var needsClientUpload = false;
        for (var attrib = 0; attrib < GL.currentContext.maxVertexAttribs; ++attrib) {
            var clientBuffer = GL.currentContext.clientBuffers[attrib];
            if (clientBuffer && clientBuffer.clientside && clientBuffer.enabled) {
                needsClientUpload = true;
                break;
            }
        }
        if (!needsClientUpload || count <= 0 || offset < 0) {
            return -1;
        }

        var elementSize = 0;
        if (type === 0x1401) { // GL_UNSIGNED_BYTE
            elementSize = 1;
        } else if (type === 0x1403) { // GL_UNSIGNED_SHORT
            elementSize = 2;
        } else if (type === 0x1405) { // GL_UNSIGNED_INT
            elementSize = 4;
        } else {
            return -1;
        }

        var buffer = GLctx.getParameter(0x8895); // GL_ELEMENT_ARRAY_BUFFER_BINDING
        var buffers = Module['boxedwineElementArrayBufferBytes'];
        var bytes = buffer && buffers ? buffers.get(buffer) : null;
        var end = offset + count * elementSize;
        if (!bytes || end > bytes.length) {
            return -1;
        }

        var view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
        var maxIndex = 0;
        if (elementSize === 1) {
            for (var byteAt = offset; byteAt < end; ++byteAt) {
                if (bytes[byteAt] > maxIndex) {
                    maxIndex = bytes[byteAt];
                }
            }
        } else if (elementSize === 2) {
            for (var shortAt = offset; shortAt < end; shortAt += 2) {
                var shortIndex = view.getUint16(shortAt, true);
                if (shortIndex > maxIndex) {
                    maxIndex = shortIndex;
                }
            }
        } else {
            for (var intAt = offset; intAt < end; intAt += 4) {
                var intIndex = view.getUint32(intAt, true);
                if (intIndex > maxIndex) {
                    maxIndex = intIndex;
                }
            }
        }

        Module['boxedwineElementArrayClientVertexCount'] = maxIndex + 1;
        return maxIndex;
    });
#endif

void glcommon_recordElementArrayBufferData(const GLvoid* data, GLsizeiptr size) {
#ifdef __EMSCRIPTEN__
    if (size >= 0) {
        boxedwine_record_element_array_buffer_data_js((int)(uintptr_t)data,
            (int)size);
    }
#endif
}

void glcommon_recordElementArrayBufferSubData(GLintptr offset, const GLvoid* data,
        GLsizeiptr size) {
#ifdef __EMSCRIPTEN__
    if (offset >= 0 && size > 0 && data) {
        boxedwine_record_element_array_buffer_sub_data_js((int)offset,
            (int)(uintptr_t)data, (int)size);
    }
#endif
}

void glcommon_recordElementArrayBufferUnmap(GLenum target) {
#ifdef __EMSCRIPTEN__
    boxedwine_record_element_array_buffer_unmap_js((int)target);
#endif
}

bool glcommon_getInternalformatSampleCount(GLenum target, GLenum internalformat,
        GLenum pname, GLsizei bufSize, GLint* params) {
#ifdef __EMSCRIPTEN__
    if (pname == 0x9380) { // GL_NUM_SAMPLE_COUNTS
        boxedwine_get_internalformat_sample_count_js((int)target, (int)internalformat,
            (int)bufSize, (int)(uintptr_t)params);
        return true;
    }
#endif
    return false;
}

bool glcommon_flushMappedBufferRange(GLenum target, GLintptr offset,
        GLsizeiptr length) {
#ifdef __EMSCRIPTEN__
    return boxedwine_flush_mapped_buffer_range_js((int)target, (int)offset,
        (int)length) != 0;
#else
    return false;
#endif
}

bool glcommon_uploadToMappedBuffer(CPU* cpu, GLenum target, GLintptr offset,
        GLsizeiptr size, const void* data) {
#ifdef _WIN32
    // Mesa D3D12 (25.0.0 through 26.2.4) rejects PIPE_MAP_DIRECTLY, which
    // BufferSubData uses for an already mapped buffer. With Gallium threading
    // this crashes in tc_buffer_map; without it the upload is silently lost.
    // WineD3D uses coherent persistent mappings for its vertex streaming buffer.
    const char* renderer = (const char*)GL_FUNC(pglGetString)(GL_RENDERER);
    const char* version = (const char*)GL_FUNC(pglGetString)(GL_VERSION);
    if (!renderer || strncmp(renderer, "D3D12 (", 7) || !version || !strstr(version, "Mesa") ||
            offset < 0 || size <= 0 || !data || !ext_glGetBufferParameteriv ||
            !ext_glGetBufferParameteri64v || !ext_glGetBufferPointerv) {
        return false;
    }
    GLint access = 0, storage = 0;
    GL_FUNC(ext_glGetBufferParameteriv)(target, GL_BUFFER_ACCESS_FLAGS, &access);
    constexpr GLint requiredAccess = GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT | GL_MAP_WRITE_BIT;
    if ((access & requiredAccess) != requiredAccess) {
        return false;
    }
    // Preserve BufferSubData's validation: immutable storage must allow updates.
    GL_FUNC(ext_glGetBufferParameteriv)(target, GL_BUFFER_STORAGE_FLAGS, &storage);
    if (!(storage & GL_DYNAMIC_STORAGE_BIT)) {
        return false;
    }
    GLint64 mapOffset = 0, mapLength = 0;
    void* mapped = nullptr;
    GL_FUNC(ext_glGetBufferParameteri64v)(target, GL_BUFFER_MAP_OFFSET, &mapOffset);
    GL_FUNC(ext_glGetBufferParameteri64v)(target, GL_BUFFER_MAP_LENGTH, &mapLength);
    GL_FUNC(ext_glGetBufferPointerv)(target, GL_BUFFER_MAP_POINTER, &mapped);
    if (!mapped || mapOffset < 0 || mapLength < 0 || offset < mapOffset ||
            size > mapLength || offset - mapOffset > mapLength - size) {
        return false;
    }
    // BufferSubData orders uploads after preceding draws. A CPU write through
    // the coherent mapping must wait for those draws before changing the data.
    int99Callback[Finish](cpu);
    memcpy((U8*)mapped + (offset - mapOffset), data, (size_t)size);
    return true;
#else
    return false;
#endif
}

U32 glcommon_prepareElementArrayClientDraw(GLenum type, GLsizei count, U32 offset) {
#ifdef __EMSCRIPTEN__
    double maxIndex = boxedwine_prepare_element_array_client_draw_js(
        (int)type, (int)offset, (int)count);
    if (maxIndex >= 0.0 && maxIndex < 4294967295.0) {
        return (U32)maxIndex + 1;
    }
#endif
    return count > 0 ? (U32)count : 0;
}

#ifdef __EMSCRIPTEN__
EM_JS_DEPS(boxedwine_read_pixels_client, "$heapObjectForWebGLType");
EM_JS(void, boxedwine_read_pixels_client, (int x, int y, int width, int height, int format, int type, int pixels, int byteLength), {
    var heap = heapObjectForWebGLType(type);
    var address = pixels >>> 0;
    var size = byteLength >>> 0;
    // Emscripten's fallback for heaps above 2 GB sizes this view using UNPACK
    // state. Use the marshaller's PACK span, without a large WebGL dstOffset.
    var view = heap.subarray(address / heap.BYTES_PER_ELEMENT,
        (address + size) / heap.BYTES_PER_ELEMENT);
    GLctx.readPixels(x, y, width, height, format, type, view);
});

// Chrome's RGB565-to-RGBA8 readPixels conversion is slow. A GPU blit to
// RGBA8 followed by readback is faster, but can round the expanded channels
// differently. All 5/6 source bits survive that blit: the end helper recovers
// them and applies readPixels' normalized-integer conversion. Restrict this
// path to RGB565; RGBA8 cannot preserve every bit of higher-precision sources.
// Returns 1 with the scratch framebuffer bound for reading at 0,0; the end
// helper then restores the binding and corrects only the written pixels.
EM_JS(int, boxedwine_read_pixels_blit_begin, (int x, int y, int width, int height, int format, int type, int byteLength), {
    var gl = GLctx;
    if (!gl || typeof WebGL2RenderingContext === 'undefined' || !(gl instanceof WebGL2RenderingContext)
            || format != 0x1908 /* GL_RGBA */ || type != 0x1401 /* GL_UNSIGNED_BYTE */
            || x < 0 || y < 0 || width <= 0 || height <= 0 || width * height < 256 * 256
            || gl.getParameter(gl.PIXEL_PACK_BUFFER_BINDING)) {
        return 0;
    }
    var readFbo = gl.getParameter(gl.READ_FRAMEBUFFER_BINDING);
    if (!readFbo || gl.getParameter(gl.READ_BUFFER) == gl.NONE
            || gl.checkFramebufferStatus(gl.READ_FRAMEBUFFER) != gl.FRAMEBUFFER_COMPLETE
            || gl.getParameter(gl.IMPLEMENTATION_COLOR_READ_FORMAT) != gl.RGB
            || gl.getParameter(gl.IMPLEMENTATION_COLOR_READ_TYPE) != gl.UNSIGNED_SHORT_5_6_5) {
        return 0;
    }
    // Do not turn an invalid read into a successful read of the scratch FBO,
    // or correct destination bytes that readPixels would leave untouched.
    var readBuffer = gl.getParameter(gl.READ_BUFFER);
    if (gl.getFramebufferAttachmentParameter(gl.READ_FRAMEBUFFER, readBuffer,
            gl.FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE) == gl.RENDERBUFFER) {
        var renderbuffer = gl.getParameter(gl.RENDERBUFFER_BINDING);
        gl.bindRenderbuffer(gl.RENDERBUFFER, gl.getFramebufferAttachmentParameter(
            gl.READ_FRAMEBUFFER, readBuffer, gl.FRAMEBUFFER_ATTACHMENT_OBJECT_NAME));
        var samples = gl.getRenderbufferParameter(gl.RENDERBUFFER, gl.RENDERBUFFER_SAMPLES);
        gl.bindRenderbuffer(gl.RENDERBUFFER, renderbuffer);
        if (samples) return 0;
    }
    var rowLength = gl.getParameter(gl.PACK_ROW_LENGTH) || width;
    var skipPixels = gl.getParameter(gl.PACK_SKIP_PIXELS);
    var skipRows = gl.getParameter(gl.PACK_SKIP_ROWS);
    var alignment = gl.getParameter(gl.PACK_ALIGNMENT);
    var stride = Math.ceil(rowLength * 4 / alignment) * alignment;
    var offset = skipRows * stride + skipPixels * 4;
    if (skipPixels + width > rowLength || offset + (height - 1) * stride + width * 4 > (byteLength >>> 0)) {
        return 0;
    }
    var state = Module['boxedwineReadPixelsBlit'];
    if (!state || state.gl !== gl) {
        state = Module['boxedwineReadPixelsBlit'] = { gl: gl, fbo: gl.createFramebuffer(), texture: null, width: 0, height: 0 };
        state.expand5 = new Uint8Array(256);
        state.expand6 = new Uint8Array(256);
        for (var i = 0; i < 256; ++i) {
            state.expand5[i] = Math.round((i >> 3) * 255 / 31);
            state.expand6[i] = Math.round((i >> 2) * 255 / 63);
        }
    }
    var drawFbo = gl.getParameter(gl.DRAW_FRAMEBUFFER_BINDING);
    if (state.width < width || state.height < height) {
        var activeTexture = gl.getParameter(gl.ACTIVE_TEXTURE);
        gl.activeTexture(gl.TEXTURE0);
        var boundTexture = gl.getParameter(gl.TEXTURE_BINDING_2D);
        if (state.texture) {
            gl.deleteTexture(state.texture);
        }
        state.width = Math.max(state.width, width);
        state.height = Math.max(state.height, height);
        state.texture = gl.createTexture();
        gl.bindTexture(gl.TEXTURE_2D, state.texture);
        gl.texStorage2D(gl.TEXTURE_2D, 1, gl.RGBA8, state.width, state.height);
        gl.bindTexture(gl.TEXTURE_2D, boundTexture);
        gl.activeTexture(activeTexture);
        gl.bindFramebuffer(gl.DRAW_FRAMEBUFFER, state.fbo);
        gl.framebufferTexture2D(gl.DRAW_FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, state.texture, 0);
    }
    gl.bindFramebuffer(gl.DRAW_FRAMEBUFFER, state.fbo);
    if (gl.checkFramebufferStatus(gl.DRAW_FRAMEBUFFER) != gl.FRAMEBUFFER_COMPLETE) {
        gl.bindFramebuffer(gl.DRAW_FRAMEBUFFER, drawFbo);
        return 0;
    }
    // The blit honours the scissor test and, conservatively, the colour mask
    // and rasterizer discard; readPixels honours none of them.
    var scissor = gl.isEnabled(gl.SCISSOR_TEST);
    var discard = gl.isEnabled(gl.RASTERIZER_DISCARD);
    var colorMask = gl.getParameter(gl.COLOR_WRITEMASK);
    if (scissor) gl.disable(gl.SCISSOR_TEST);
    if (discard) gl.disable(gl.RASTERIZER_DISCARD);
    gl.colorMask(true, true, true, true);
    gl.bindFramebuffer(gl.DRAW_FRAMEBUFFER, state.fbo);
    gl.blitFramebuffer(x, y, x + width, y + height, 0, 0, width, height, gl.COLOR_BUFFER_BIT, gl.NEAREST);
    gl.colorMask(colorMask[0], colorMask[1], colorMask[2], colorMask[3]);
    if (scissor) gl.enable(gl.SCISSOR_TEST);
    if (discard) gl.enable(gl.RASTERIZER_DISCARD);
    gl.bindFramebuffer(gl.DRAW_FRAMEBUFFER, drawFbo);
    gl.bindFramebuffer(gl.READ_FRAMEBUFFER, state.fbo);
    state.readFbo = readFbo;
    state.readWidth = width;
    state.readHeight = height;
    state.offset = offset;
    state.stride = stride;
    return 1;
});

EM_JS(void, boxedwine_read_pixels_blit_end, (int pixels), {
    var state = Module['boxedwineReadPixelsBlit'];
    state.gl.bindFramebuffer(state.gl.READ_FRAMEBUFFER, state.readFbo);
    state.readFbo = null;
    if (state.gl.isContextLost()) return;
    var row = (pixels >>> 0) + state.offset;
    var expand5 = state.expand5, expand6 = state.expand6;
    for (var y = 0; y < state.readHeight; ++y, row += state.stride) {
        var end = row + state.readWidth * 4;
        for (var p = row; p < end; p += 4) {
            HEAPU8[p] = expand5[HEAPU8[p]];
            HEAPU8[p + 1] = expand6[HEAPU8[p + 1]];
            HEAPU8[p + 2] = expand5[HEAPU8[p + 2]];
        }
    }
});
#endif

#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_MULTI_THREADED)
EM_JS(void, boxedwine_read_pixels_temp_rgba8, (int x, int y, int width, int height, int format, int type, int pixels, int byteLength), {
    var size = byteLength >>> 0;
    var buffer = Module['boxedwineReadPixelsTempRGBA8'];
    if (!buffer || buffer.length < size) {
        buffer = new Uint8Array(size);
        Module['boxedwineReadPixelsTempRGBA8'] = buffer;
    }
    var view = buffer.subarray(0, size);
    var address = pixels >>> 0;
    // Preserve skipped pixels, row padding, and all destination bytes if GL
    // rejects the read. The host pack state determines the actual write layout.
    view.set(HEAPU8.subarray(address, address + size));
    GLctx.readPixels(x, y, width, height, format, type, view);
    HEAPU8.set(view, address);
});

static bool glReadPixelsTempBufferEnabled() {
    static int enabled = -1;
    if (enabled == -1) {
        const char* value = getenv("BOXEDWINE_GL_READPIXELS_TEMP_BUFFER");
        enabled = (!value || !value[0]) ? 1 : value[0] != '0';
    }
    return enabled != 0;
}
#endif

static bool isOpenGLProcAddressAvailable(const char* name) {
    if (!name || name[0] != 'g' || name[1] != 'l' || name[2] == 'X') {
        return false;
    }

#if defined(__EMSCRIPTEN__)
    if (boxedwineIsUnsupportedEmscriptenGLProcAddress(name)) {
        return false;
    }
    // This core entry uses our typed WebGL wrapper, not SDL's desktop lookup.
    if (!strcmp(name, "glDepthRange")) {
        return true;
    }
#endif

#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_MULTI_THREADED)
    // Wine resolves its GL dispatch table before it creates and makes its
    // first context current. The cached pgl/ext_gl pointers are populated
    // when that first context becomes current, so they are still null during
    // this initial query. Emscripten's proc lookup is context-independent and
    // lets us distinguish callable WebGL entry points from unsupported legacy
    // GL functions without advertising every generated BoxedWine wrapper.
#define BOXEDWINE_GL_PROC_AVAILABLE(proc) ((proc) != nullptr || SDL_GL_GetProcAddress(name) != nullptr)
#else
#define BOXEDWINE_GL_PROC_AVAILABLE(proc) ((proc) != nullptr)
#endif

    // These two core functions have backend callbacks rather than generated
    // pgl entries, but must still be discoverable through EGL and GLX.
    if (!strcmp(name, "glFinish")) {
        return BOXEDWINE_GL_PROC_AVAILABLE(int99Callback && Finish < int99CallbackSize ? int99Callback[Finish] : nullptr);
    }
    if (!strcmp(name, "glFlush")) {
        return BOXEDWINE_GL_PROC_AVAILABLE(int99Callback && Flush < int99CallbackSize ? int99Callback[Flush] : nullptr);
    }

#undef GL_FUNCTION
#define GL_FUNCTION(func, RET, PARAMS, ARGS, PRE, POST, LOG) if (!strcmp(name, "gl" #func)) return BOXEDWINE_GL_PROC_AVAILABLE(pgl##func);

#undef GL_FUNCTION_FMT
#define GL_FUNCTION_FMT(func, RET, PARAMS, ARGS, PRE, POST, LOG) if (!strcmp(name, "gl" #func)) return BOXEDWINE_GL_PROC_AVAILABLE(pgl##func);

#undef GL_FUNCTION_CUSTOM
#define GL_FUNCTION_CUSTOM(func, RET, PARAMS) if (!strcmp(name, "gl" #func)) return BOXEDWINE_GL_PROC_AVAILABLE(pgl##func);

#undef GL_EXT_FUNCTION
#define GL_EXT_FUNCTION(func, RET, PARAMS) if (!strcmp(name, "gl" #func)) return BOXEDWINE_GL_PROC_AVAILABLE(ext_gl##func);

#include "glfunctions.h"
#include "glfunctions_ext.h"

#undef BOXEDWINE_GL_PROC_AVAILABLE

    return false;
}

void glcommon_glProcAddressAvailable(CPU* cpu) {
#ifndef __EMSCRIPTEN__
    // Wine resolves its core GL dispatch table before creating a context.
    // Initialize the native backend so those cached entry points are populated.
    KNativeSystem::getOpenGL();
#endif
    EAX = isOpenGLProcAddressAvailable(marshalsz(cpu, ARG1)) ? 1 : 0;
}

#ifdef BOXEDWINE_OPENGL_BOOTSTRAP_TEST_ONLY
bool glcommon_testOpenGLProcAddressAvailable(const char* name) {
    return isOpenGLProcAddressAvailable(name);
}
#endif

float fARG(CPU* cpu, U32 arg) {
    struct int2Float i;
    i.i = arg;
    return i.f;
}

double dARG(CPU* cpu, int address) {
    struct long2Double i;
    i.l = cpu->memory->readq(address);
    return i.d;
}

#ifndef DISABLE_GL_EXTENSIONS
static const char* extentions[] = {
#include "glfunctions_ext_def.h"
    // Shader-language capabilities have no entry points in the generated list.
    // Wine needs integer mix for SM4 / D3D10 (e.g. 3DMark Vantage). Only expose
    // it when it is present in the host's extension string.
    "GL_EXT_shader_integer_mix",
    // This extension adds query targets, using the existing query entry points.
    // Wine uses it for stream-output overflow queries (3DMark Vantage).
    "GL_ARB_transform_feedback_overflow_query",
#ifndef __EMSCRIPTEN__
    // Automatic mipmap generation uses existing texture parameters, so it
    // has no entry points in the generated list. Preserve host support for
    // desktop clients that require the extension (e.g. Cities in Motion).
    "GL_SGIS_generate_mipmap",
#endif
#ifdef __EMSCRIPTEN__
    // Capability-only WebGL extensions. Preserve the browser's actual list so
    // Wine can distinguish float storage, rendering, blending and filtering.
    "GL_EXT_color_buffer_float",
    "GL_EXT_color_buffer_half_float",
    "GL_EXT_float_blend",
    "GL_OES_texture_float_linear",
#endif
};
#endif

// const GLubyte *glGetStringi(GLenum name, GLuint index);
void glcommon_glGetString(CPU* cpu);
void glcommon_glGetStringi(CPU* cpu) { 
    GLenum pname = ARG1;
    if (pname == GL_EXTENSIONS) {
        GLuint index = ARG2;
        if (!cpu->thread->process->glStringsiExtensions) {
            glcommon_glGetString(cpu);
        }
        if (index < cpu->thread->process->glStringsiExtensionsOffset.size()) {
            EAX = cpu->thread->process->glStringsiExtensions + cpu->thread->process->glStringsiExtensionsOffset[index];
        } else {
            EAX = 0;
        }
    } else {
        glcommon_glGetString(cpu);
    }
}

extern int sdlScaleX;
extern int sdlScaleY;

void glcommon_glViewport(CPU* cpu) {
    GLint x = ARG1;
    GLint y = ARG2;
    GLsizei width = ARG3;
    GLsizei height = ARG4;
    GL_FUNC(pglViewport)(x, y, width, height);
}

void glcommon_glClearDepth(CPU* cpu) {
#if defined(__EMSCRIPTEN__)
    glClearDepthf((GLfloat)dARG1);
#else
    if (GL_FUNC(pglClearDepth)) {
        GL_FUNC(pglClearDepth)(dARG1);
    }
#endif
    GL_LOG("glClearDepth GLclampd depth=%f", dARG1);
}

void glcommon_glDepthRange(CPU* cpu) {
#if defined(__EMSCRIPTEN__)
    // The desktop proc-address entry does not update WebGL depth state.
    glDepthRangef((GLfloat)dARG1, (GLfloat)dARG3);
#else
    GL_FUNC(pglDepthRange)(dARG1, dARG3);
#endif
    GL_LOG("glDepthRange GLclampd near=%f, GLclampd far=%f", dARG1, dARG3);
}

void glcommon_glDepthFunc(CPU* cpu) {
#if defined(__EMSCRIPTEN__)
    glDepthFunc(ARG1);
#else
    if (GL_FUNC(pglDepthFunc)) {
        GL_FUNC(pglDepthFunc)(ARG1);
    }
#endif
    GL_LOG("glDepthFunc GLenum func=%d", ARG1);
}

void glcommon_glDepthMask(CPU* cpu) {
#if defined(__EMSCRIPTEN__)
    glDepthMask((GLboolean)ARG1);
#else
    if (GL_FUNC(pglDepthMask)) {
        GL_FUNC(pglDepthMask)((GLboolean)ARG1);
    }
#endif
    GL_LOG("glDepthMask GLboolean flag=%d", ARG1);
}

static GLfloat* feedbackBuffer;
static GLsizei feedbackBufferSize;
static GLsizei feedbackSize;
static U32 feedbackBufferAddress;

void glcommon_glFeedbackBuffer(CPU* cpu) {
    GLsizei size = ARG1;
    GLenum type = ARG2;

    if (size > feedbackBufferSize) {
        if (feedbackBuffer) {
            delete[] feedbackBuffer;
        }
        feedbackBuffer = new GLfloat[size];
        feedbackBufferSize = size;
    }
    cpu->memory->memcpy(feedbackBuffer, ARG3, size * sizeof(GLfloat));
    GL_FUNC(pglFeedbackBuffer)(size, type, feedbackBuffer);
    feedbackBufferAddress = ARG3;
    feedbackSize = size;
}

static GLuint* selectBuffer;
static GLsizei selectBufferSize;
static GLsizei selectSize;
static U32 selectBufferAddress;

void glcommon_glSelectBuffer(CPU* cpu) {
    GLsizei size = ARG1;

    if (size > selectBufferSize) {
        if (selectBuffer) {
            delete[] selectBuffer;
        }
        selectBuffer = new GLuint[size];
        selectBufferSize = size;
    }
    cpu->memory->memcpy(selectBuffer, ARG2, size*sizeof(GLuint));
    GL_FUNC(pglSelectBuffer)(size, selectBuffer);
    selectBufferAddress = ARG2;
    selectSize = size;
}

// changed this to an invalid value to fix motorhead under windows.  I will need to reevaluate why it was necessary for ma
static const char* addedExt[] = {
#ifdef __EMSCRIPTEN__
    // WebGL supplies sample lists; our wrapper also supplies their length.
    // Wine's WGL dispatch requires this extension before exposing the query.
    "GL_ARB_internalformat_query",
    // Uniform buffers are core in WebGL 2. Our desktop-style version is 3.0,
    // so Wine needs the extension name to expose the OpenGL 3.1 entry points.
    "GL_ARB_uniform_buffer_object",
#endif
    "WGL_ARB_create_context_Invalid"
};

static const char* getFilteredExtensionString(KProcess* process) {
#ifdef DISABLE_GL_EXTENSIONS
    process->numberOfExtensions = 1;
    return "GL_EXT_texture3D";
#else
#ifdef __EMSCRIPTEN__
    static const char* webglFallbackExt =
        "GL_ARB_fragment_shader "
        "GL_ARB_framebuffer_object "
        "GL_ARB_internalformat_query "
        "GL_ARB_shading_language_100 "
        "GL_ARB_texture_non_power_of_two "
        "GL_ARB_vertex_buffer_object "
        "GL_ARB_vertex_shader "
        "GL_EXT_framebuffer_object "
        "GL_EXT_texture3D "
        "WGL_ARB_create_context_Invalid";
    if (!emscripten_webgl_get_current_context()) {
        process->numberOfExtensions = 10;
        return webglFallbackExt;
    }
#endif
#ifdef __EMSCRIPTEN__
    // Explicit enabling bypasses Emscripten's filtered default extension list.
    // Keep availability tied to this actual context, including the disabled case.
    const char* sampleVariablesExt = "GL_OES_sample_variables";
    bool sampleVariables = (!glExt.length() || strstr(glExt.c_str(), sampleVariablesExt))
            && emscripten_webgl_enable_extension(emscripten_webgl_get_current_context(), "OES_sample_variables");
    const char* clipDistanceExt = "GL_WEBGL_clip_cull_distance";
    bool clipDistance = (!glExt.length() || strstr(glExt.c_str(), clipDistanceExt))
            && emscripten_webgl_enable_extension(emscripten_webgl_get_current_context(), "WEBGL_clip_cull_distance");
    unsigned extensionIndex = (sampleVariables ? 1 : 0) | (clipDistance ? 2 : 0);
    thread_local static char* extensionStrings[4] = {};
    thread_local static U32 extensionCounts[4] = {};
    char*& ext = extensionStrings[extensionIndex];
    U32& extensionCount = extensionCounts[extensionIndex];
#else
    static char* ext;
    static U32 extensionCount;
#endif

    if (!ext) {
        const char* result = (const char*)GL_FUNC(pglGetString)(GL_EXTENSIONS);
        U32 len = result ? (U32)strlen(result) + 1 : 1;
        for (U32 i = 0; i < sizeof(addedExt) / sizeof(*addedExt); i++) {
            len += (U32)strlen(addedExt[i]) + 1;
        }
#ifdef __EMSCRIPTEN__
        if (sampleVariables)
            len += (U32)strlen(sampleVariablesExt) + 1;
        if (clipDistance)
            len += (U32)strlen(clipDistanceExt) + 1;
#endif
        ext = new char[len];
        memset(ext, 0, len);

        if (result) {
            std::vector<BString> hardwareExt;
            std::vector<BString> supportedExt;
            B(result).split(' ', hardwareExt);
            for (U32 i = 0; i < sizeof(extentions) / sizeof(char*); i++) {
                supportedExt.push_back(BString::copy(extentions[i]));
            }
            for (U32 i = 0; i < hardwareExt.size(); i++) {
#if defined(__EMSCRIPTEN__)
                if (hardwareExt[i] == "GL_OES_fixed_point" || hardwareExt[i] == "GL_ARB_imaging" || hardwareExt[i] == "GL_EXT_convolution" || hardwareExt[i] == "GL_EXT_histogram" || hardwareExt[i] == "GL_SGI_color_table") {
                    continue;
                }
                // WebGL exposes S3TC through WEBGL_compressed_texture_s3tc,
                // while desktop GL clients (including WineD3D) look for the
                // equivalent GL_EXT_texture_compression_s3tc capability.
                if (hardwareExt[i] == "GL_WEBGL_compressed_texture_s3tc") {
                    static const char* s3tcExt = "GL_EXT_texture_compression_s3tc";
                    if ((!glExt.length() || strstr(glExt.c_str(), s3tcExt)) && !strstr(ext, s3tcExt)) {
                        if (ext[0] != 0)
                            strcat(ext, " ");
                        extensionCount++;
                        strcat(ext, s3tcExt);
                    }
                    continue;
                }
#endif
                if (std::find(supportedExt.begin(), supportedExt.end(), hardwareExt[i]) == supportedExt.end()) {
                    continue;
                }

                if (!glExt.length() || strstr(glExt.c_str(), hardwareExt[i].c_str())) {
                    if (ext[0] != 0)
                        strcat(ext, " ");
                    extensionCount++;
                    strcat(ext, hardwareExt[i].c_str());
                }
            }
        }

        for (U32 i = 0; i < sizeof(addedExt) / sizeof(*addedExt); i++) {
            if (ext[0] != 0)
                strcat(ext, " ");
            extensionCount++;
            strcat(ext, addedExt[i]);
        }
    }
#ifdef __EMSCRIPTEN__
    if (sampleVariables && !strstr(ext, sampleVariablesExt)) {
        if (ext[0])
            strcat(ext, " ");
        strcat(ext, sampleVariablesExt);
        extensionCount++;
    }
    if (clipDistance && !strstr(ext, clipDistanceExt)) {
        if (ext[0])
            strcat(ext, " ");
        strcat(ext, clipDistanceExt);
        extensionCount++;
    }
#endif
    process->numberOfExtensions = extensionCount;
    return ext;
#endif
}

void glcommon_glGetIntegerv(CPU* cpu) {
    GLenum pname = ARG1;
    if (pname == GL_NUM_EXTENSIONS) {
        getFilteredExtensionString(cpu->thread->process.get());
        cpu->memory->writed(ARG2, cpu->thread->process->numberOfExtensions);
    } else {
        MarshalReadWrite<GLint> buffer(cpu, ARG2, getSize(ARG1));
        GL_FUNC(pglGetIntegerv)(pname, buffer.getPtr());
    }
}

void glcommon_glRenderMode(CPU* cpu) {
    GLenum mode = ARG1;
    GLint current;
    GL_FUNC(pglGetIntegerv)(GL_RENDER_MODE, &current);
    EAX = GL_FUNC(pglRenderMode)(mode);
    // could be -1
    if (mode == GL_RENDER) {
        if (current == GL_FEEDBACK && EAX < (U32)feedbackBufferSize) {
            marshalBackArray<GLfloat>(cpu, feedbackBuffer, feedbackBufferAddress, feedbackSize);
        } if (current == GL_SELECT && EAX < (U32)selectBufferSize) {
            marshalBackArray<GLuint>(cpu, selectBuffer, selectBufferAddress, selectSize);
        }
    }
}

void glcommon_glDisableClientState(CPU* cpu) {
    GLenum cap = ARG1;
    GL_FUNC(pglDisableClientState)(cap);
    if (cap == GL_COLOR_ARRAY) {
        cpu->thread->glColorPointer.refreshEachCall = 0;
        cpu->thread->glColorPointer.enabled = false;
    } else if (cap == GL_EDGE_FLAG_ARRAY) {
        cpu->thread->glEdgeFlagPointer.refreshEachCall = 0;
        cpu->thread->glEdgeFlagPointer.enabled = false;
    } else if (cap == GL_FOG_COORD_ARRAY) {
        cpu->thread->glFogPointer.refreshEachCall = 0;
        cpu->thread->glFogPointer.enabled = false;
    } else if (cap == GL_INDEX_ARRAY) {
        cpu->thread->glIndexPointer.refreshEachCall = 0;
        cpu->thread->glIndexPointer.enabled = false;
    } else if (cap == GL_NORMAL_ARRAY) {
        cpu->thread->glNormalPointer.refreshEachCall = 0;
        cpu->thread->glNormalPointer.enabled = false;
    } else if (cap == GL_SECONDARY_COLOR_ARRAY) {
        cpu->thread->glSecondaryColorPointer.refreshEachCall = 0;
        cpu->thread->glSecondaryColorPointer.enabled = false;
    } else if (cap == GL_TEXTURE_COORD_ARRAY) {
        OpenGLVetexPointer* p = getCurrentTexCoordPointer(cpu);
        p->refreshEachCall = 0;
        p->enabled = false;
    } else if (cap == GL_VERTEX_ARRAY) {
        cpu->thread->glVertextPointer.refreshEachCall = 0;
        cpu->thread->glVertextPointer.enabled = false;
    }
}

void glcommon_glEnableClientState(CPU* cpu) {
    GLenum cap = ARG1;
    GL_FUNC(pglEnableClientState)(cap);
    if (cap == GL_COLOR_ARRAY) {
        cpu->thread->glColorPointer.refreshEachCall = !cpu->thread->glColorPointer.isArrayBuffer;
        cpu->thread->glColorPointer.enabled = true;
    }
    else if (cap == GL_EDGE_FLAG_ARRAY) {
        cpu->thread->glEdgeFlagPointer.refreshEachCall = !cpu->thread->glEdgeFlagPointer.isArrayBuffer;
        cpu->thread->glEdgeFlagPointer.enabled = true;
    }
    else if (cap == GL_FOG_COORD_ARRAY) {
        cpu->thread->glFogPointer.refreshEachCall = !cpu->thread->glFogPointer.isArrayBuffer;
        cpu->thread->glFogPointer.enabled = true;
    }
    else if (cap == GL_INDEX_ARRAY) {
        cpu->thread->glIndexPointer.refreshEachCall = !cpu->thread->glIndexPointer.isArrayBuffer;
        cpu->thread->glIndexPointer.enabled = true;
    }
    else if (cap == GL_NORMAL_ARRAY) {
        cpu->thread->glNormalPointer.refreshEachCall = !cpu->thread->glNormalPointer.isArrayBuffer;
        cpu->thread->glNormalPointer.enabled = true;
    }
    else if (cap == GL_SECONDARY_COLOR_ARRAY) {
        cpu->thread->glSecondaryColorPointer.refreshEachCall = !cpu->thread->glSecondaryColorPointer.isArrayBuffer;
        cpu->thread->glSecondaryColorPointer.enabled = true;
    }
    else if (cap == GL_TEXTURE_COORD_ARRAY) {
        OpenGLVetexPointer* p = getCurrentTexCoordPointer(cpu);
        p->refreshEachCall = !p->isArrayBuffer;
        p->enabled = true;
    }
    else if (cap == GL_VERTEX_ARRAY) {
        cpu->thread->glVertextPointer.refreshEachCall = !cpu->thread->glVertextPointer.isArrayBuffer;
        cpu->thread->glVertextPointer.enabled = true;
    }
}

template <typename T>
U32 getLargestValue(T* p, U32 count) {
    U32 result = 0;
    for (U32 i = 0; i < count; i++) {
        if (p[i] > result) {
            result = p[i];
        }
    }
    return result;
}

U32 getLargestIndexInType(GLenum type, GLsizei count, const GLvoid* p) {
    switch (type) {
    case GL_UNSIGNED_BYTE: return getLargestValue<GLubyte>((GLubyte*)p, count);
    case GL_UNSIGNED_SHORT: return getLargestValue<GLushort>((GLushort*)p, count);
    case GL_UNSIGNED_INT: return getLargestValue<GLuint>((GLuint*)p, count);
    default:
        kpanic_fmt("marshalType unknown type: %d", type);
        return 0;
    }
}

void glcommon_glDrawElements(CPU* cpu) {
    GLenum mode = ARG1;
    GLsizei count = ARG2;
    GLenum type = ARG3;
    U32 indices = ARG4;
    const GLvoid* p = nullptr;

    if (ELEMENT_ARRAY_BUFFER()) {
        p = (const GLvoid*)pARG4;
        updateVertexPointers(cpu,
            glcommon_prepareElementArrayClientDraw(type, count, indices));
        GL_LOG("glDrawElements mode=%x count=%d type=%x", mode, count, type);
    } else {
        p = marshalType(cpu, type, count, indices);
        U32 lastIndex = getLargestIndexInType(type, count, p);
        updateVertexPointers(cpu, lastIndex+1);
        GL_LOG("glDrawElements mode=%x count=%d type=%x lastIndex=%d", mode, count, type, lastIndex);
    }    
    GL_FUNC(pglDrawElements)(mode, count, type, p);
}

void glcommon_glArrayElement(CPU* cpu) {
    marshalArrayElement(cpu, ARG1);
    GL_LOG("glArrayElement GLint i=%d", ARG1);
}

void glcommon_glPopClientAttrib(CPU* cpu) {
    GL_FUNC(pglPopClientAttrib)();
    syncClientActiveTextureFromHost(cpu);
    GL_LOG_NO_FMT("glPopClientAttrib");
}

void printOpenGLInfo() {
    klog_fmt("GL Vendor: %s", (const char*)GL_FUNC(pglGetString)(GL_VENDOR));
    klog_fmt("GL Renderer: %s", (const char*)GL_FUNC(pglGetString)(GL_RENDERER));
    klog_fmt("GL Version: %s", (const char*)GL_FUNC(pglGetString)(GL_VERSION));
}

// GLAPI const GLubyte* APIENTRY glGetString( GLenum name ) {
void glcommon_glGetString(CPU* cpu) {
    U32 name = ARG1;
    const char* result;
#ifdef __EMSCRIPTEN__
    switch (name) {
    case GL_VENDOR:
        result = "BoxedWine";
        break;
    case GL_RENDERER:
        result = "BoxedWine WebGL";
        break;
    case GL_VERSION:
        result = "3.0 BoxedWine WebGL";
        break;
    case 0x8B8C: /* GL_SHADING_LANGUAGE_VERSION */
        result = "3.00 BoxedWine WebGL";
        break;
    default:
        if (!emscripten_webgl_get_current_context()) {
            EAX = 0;
            return;
        }
        result = (const char*)GL_FUNC(pglGetString)(name);
        break;
    }
#else
    result = (const char*)GL_FUNC(pglGetString)(name);
#endif
    KProcess* process = cpu->thread->process.get();

    if (name == GL_EXTENSIONS) {
        result = getFilteredExtensionString(process);
        GL_LOG("glGetString GLenum name=GL_EXTENSIONS ret=%s", result);
    }

    if (name == GL_EXTENSIONS && !cpu->thread->process->glStringsiExtensions) {
        U32 len = (U32)strlen(result)+1;
        U32 address = cpu->memory->mmap(cpu->thread, 0, len, K_PROT_WRITE|K_PROT_READ, K_MAP_PRIVATE | K_MAP_ANONYMOUS, -1, 0);
        cpu->memory->memcpy(address, (void*)result, len);
        cpu->thread->process->glStringsiExtensions = address;
        cpu->thread->process->glStringsiExtensionsOffset.push_back(0);

        for (int i = 0; i < (int)len; i++) {
            char c = result[i];
            if (c == ' ') {
                cpu->memory->writeb(address+i, 0);
                cpu->thread->process->glStringsiExtensionsOffset.push_back(i + 1);
            }
        }
    }
    U32 previousAddress = 0;
    if (result && process->glStrings.get(name, previousAddress)) {
        if (process->memory->memcmp(previousAddress, result, (U32)strlen(result)+1) == 0) {
            EAX = previousAddress;
            return;
        }
    }
    if (!result) {
        EAX = 0;
    } else {
        U32 len = (U32)strlen(result) + 1;
        U32 address = cpu->memory->mmap(cpu->thread, 0, len, K_PROT_WRITE | K_PROT_READ, K_MAP_PRIVATE | K_MAP_ANONYMOUS, -1, 0);
        cpu->memory->memcpy(address, (void*)result, len);

        process->glStrings.set(name, address);
        EAX = address;
    }
}

static bool is3DTextureImageTarget(GLenum target) {
    switch (target) {
    case GL_TEXTURE_3D:
        return true;
#ifdef GL_TEXTURE_2D_ARRAY
    case GL_TEXTURE_2D_ARRAY:
        return true;
#endif
#if defined(GL_TEXTURE_2D_ARRAY_EXT) && (!defined(GL_TEXTURE_2D_ARRAY) || GL_TEXTURE_2D_ARRAY_EXT != GL_TEXTURE_2D_ARRAY)
    case GL_TEXTURE_2D_ARRAY_EXT:
        return true;
#endif
#ifdef GL_TEXTURE_CUBE_MAP_ARRAY
    case GL_TEXTURE_CUBE_MAP_ARRAY:
        return true;
#endif
#if defined(GL_TEXTURE_CUBE_MAP_ARRAY_ARB) && (!defined(GL_TEXTURE_CUBE_MAP_ARRAY) || GL_TEXTURE_CUBE_MAP_ARRAY_ARB != GL_TEXTURE_CUBE_MAP_ARRAY)
    case GL_TEXTURE_CUBE_MAP_ARRAY_ARB:
        return true;
#endif
    default:
        return false;
    }
}

// GLAPI void APIENTRY glGetTexImage( GLenum target, GLint level, GLenum format, GLenum type, GLvoid *pixels ) {
void glcommon_glGetTexImage(CPU* cpu) {
    GLenum target = ARG1;
    GLint level = ARG2;
    GLsizei width=0;
    GLsizei height=1;
    GLsizei depth=1;
    GLenum format = ARG3;
    GLenum type = ARG4;
    U32 dimensions = 1;

    GL_FUNC(pglGetTexLevelParameteriv)(target, level, GL_TEXTURE_WIDTH, &width);
    if (target != GL_TEXTURE_1D) {
        dimensions = 2;
        GL_FUNC(pglGetTexLevelParameteriv)(target, level, GL_TEXTURE_HEIGHT, &height);
    }
    if (is3DTextureImageTarget(target)) {
        dimensions = 3;
        GL_FUNC(pglGetTexLevelParameteriv)(target, level, GL_TEXTURE_DEPTH, &depth);
    }
    MarshalReadWritePackedPixels pixels(cpu, dimensions, width, height, depth, format, type, ARG5);
    GL_FUNC(pglGetTexImage)(target, level, format, type, pixels.getPtr());
}

U32 isMap2(GLenum target) {
    switch (target) {
    case GL_MAP2_INDEX:
    case GL_MAP2_TEXTURE_COORD_1:
    case GL_MAP2_TEXTURE_COORD_2:
    case GL_MAP2_VERTEX_3: 
    case GL_MAP2_NORMAL:
    case GL_MAP2_TEXTURE_COORD_3:
    case GL_MAP2_VERTEX_4:
    case GL_MAP2_COLOR_4:
    case GL_MAP2_TEXTURE_COORD_4:
        return 1;
    }
    return 0;
}

static U32 getMapComponentCount(GLenum target) {
    return isMap2(target) ? getMap2Count(target) : getMap1Count(target);
}

// GLAPI void APIENTRY glGetMapdv( GLenum target, GLenum query, GLdouble *v ) {
void glcommon_glGetMapdv(CPU* cpu) {
    GLenum target = ARG1;
    GLenum query = ARG2;
    
    GL_LOG("glGetMapdv GLenum target=%d, GLenum query=%d, GLdouble *v=%.08x", ARG1, ARG2, ARG3);

    switch (query) {
    case GL_COEFF: {
        GLint order[2] = {};
        int count=0;

        GL_FUNC(pglGetMapiv)(target, GL_ORDER, order);
        if (isMap2(target)) {
            count = order[0]*order[1];
        } else {
            count = order[0];
        }
        count *= getMapComponentCount(target);
        MarshalReadWrite<GLdouble> buffer(cpu, ARG3, count);
        GL_FUNC(pglGetMapdv)(target, query, buffer.getPtr());
        break;
    }
    case GL_ORDER: {
        MarshalReadWrite<GLdouble> buffer(cpu, ARG3, isMap2(target) ? 2 : 1);
        GL_FUNC(pglGetMapdv)(target, query, buffer.getPtr());
        break;
    }
    case GL_DOMAIN: {
        MarshalReadWrite<GLdouble> buffer(cpu, ARG3, isMap2(target) ? 4 : 2);
        GL_FUNC(pglGetMapdv)(target, query, buffer.getPtr());
        break;
    }
    default:
        kpanic_fmt("glGetMapdv unknown query: %d", query);
    }	
}

// GLAPI void APIENTRY glGetMapfv( GLenum target, GLenum query, GLfloat *v ) {
void glcommon_glGetMapfv(CPU* cpu) {
    GLenum target = ARG1;
    GLenum query = ARG2;
    
    GL_LOG("glGetMapfv GLenum target=%d, GLenum query=%d, GLfloat *v=%.08x", ARG1, ARG2, ARG3);
    switch (query) {
    case GL_COEFF: {
        GLint order[2] = {};
        int count = 0;

        GL_FUNC(pglGetMapiv)(target, GL_ORDER, order);
        if (isMap2(target)) {
            count = order[0]*order[1];
        } else {
            count = order[0];
        }
        count *= getMapComponentCount(target);
        MarshalReadWrite<GLfloat> buffer(cpu, ARG3, count);
        GL_FUNC(pglGetMapfv)(target, query, buffer.getPtr());
        break;
    }
    case GL_ORDER: {
        MarshalReadWrite<GLfloat> buffer(cpu, ARG3, isMap2(target) ? 2 : 1);
        GL_FUNC(pglGetMapfv)(target, query, buffer.getPtr());
        break;
    }
    case GL_DOMAIN: {
        MarshalReadWrite<GLfloat> buffer(cpu, ARG3, isMap2(target) ? 4 : 2);
        GL_FUNC(pglGetMapfv)(target, query, buffer.getPtr());
        break;
    }
    default:
        kpanic_fmt("glGetMapfv unknown query: %d", query);
    }	
}

// GLAPI void APIENTRY glGetMapiv( GLenum target, GLenum query, GLint *v ) {
void glcommon_glGetMapiv(CPU* cpu) {
    GLenum target = ARG1;
    GLenum query = ARG2;
    
    GL_LOG("glGetMapiv GLenum target=%d, GLenum query=%d, GLint *v=%.08x", ARG1, ARG2, ARG3);
    switch (query) {
    case GL_COEFF: {
        GLint order[2] = {};
        int count=0;

        GL_FUNC(pglGetMapiv)(target, GL_ORDER, order);
        if (isMap2(target)) {
            count = order[0]*order[1];
        } else {
            count = order[0];
        }
        count *= getMapComponentCount(target);
        MarshalReadWrite<GLint> buffer(cpu, ARG3, count);
        GL_FUNC(pglGetMapiv)(target, query, buffer.getPtr());
        break;
    }
    case GL_ORDER: {
        MarshalReadWrite<GLint> buffer(cpu, ARG3, isMap2(target) ? 2 : 1);
        GL_FUNC(pglGetMapiv)(target, query, buffer.getPtr());
        break;
    }
    case GL_DOMAIN: {
        MarshalReadWrite<GLint> buffer(cpu, ARG3, isMap2(target) ? 4 : 2);
        GL_FUNC(pglGetMapiv)(target, query, buffer.getPtr());
        break;
    }
    default:
        kpanic_fmt("glGetMapfv unknown query: %d", query);
    }	
}

void glcommon_glTexSubImage2D(CPU* cpu) {
    GLenum target = ARG1;
    GLint level = ARG2;
    GLint xoffset = ARG3;
    GLint yoffset = ARG4;
    GLsizei width = ARG5;
    GLsizei height = ARG6;
    GLenum format = ARG7;
    GLenum type = ARG8;
    const GLvoid* pixels = PIXEL_UNPACK_BUFFER() ? (GLvoid*)pARG9 : marshalPixels(cpu, target == GL_TEXTURE_3D ? 3 : 2, width, height, 1, format, type, ARG9, xoffset, yoffset, level);

#ifdef __EMSCRIPTEN__
    std::vector<U8> tightlyPackedPixels;
    GLint unpackAlignment = 1;
    GLint unpackRowLength = 0;
    GLint unpackSkipRows = 0;
    GLint unpackSkipPixels = 0;
    bool restoreUnpackState = false;
    if (!PIXEL_UNPACK_BUFFER() && pixels && width > 0 && height > 0 &&
            type != GL_BITMAP) {
        GL_FUNC(pglGetIntegerv)(GL_UNPACK_ALIGNMENT, &unpackAlignment);
        GL_FUNC(pglGetIntegerv)(GL_UNPACK_ROW_LENGTH, &unpackRowLength);
        GL_FUNC(pglGetIntegerv)(GL_UNPACK_SKIP_ROWS, &unpackSkipRows);
        GL_FUNC(pglGetIntegerv)(GL_UNPACK_SKIP_PIXELS, &unpackSkipPixels);

        GLint bytesPerPixel = get_bytes_per_pixel(format, type);
        if (bytesPerPixel > 0 &&
                (unpackRowLength || unpackSkipRows || unpackSkipPixels)) {
            U64 sourcePixelsPerRow = unpackRowLength > 0
                ? (U64)unpackRowLength : (U64)width;
            U64 sourceRowBytes = sourcePixelsPerRow * (U64)bytesPerPixel;
            U64 alignment = unpackAlignment > 0 ? (U64)unpackAlignment : 1;
            sourceRowBytes = (sourceRowBytes + alignment - 1) & ~(alignment - 1);
            U64 packedRowBytes = (U64)width * (U64)bytesPerPixel;
            U64 packedSize = packedRowBytes * (U64)height;
            U64 sourceOffset = (U64)unpackSkipRows * sourceRowBytes
                + (U64)unpackSkipPixels * (U64)bytesPerPixel;

            if (packedSize <= SIZE_MAX && sourceOffset <= SIZE_MAX) {
                tightlyPackedPixels.resize((size_t)packedSize);
                const U8* source = (const U8*)pixels + (size_t)sourceOffset;
                for (GLsizei row = 0; row < height; ++row) {
                    std::memcpy(tightlyPackedPixels.data()
                            + (size_t)row * (size_t)packedRowBytes,
                        source + (size_t)row * (size_t)sourceRowBytes,
                        (size_t)packedRowBytes);
                }
                pixels = tightlyPackedPixels.data();
                GL_FUNC(pglPixelStorei)(GL_UNPACK_ALIGNMENT, 1);
                GL_FUNC(pglPixelStorei)(GL_UNPACK_ROW_LENGTH, 0);
                GL_FUNC(pglPixelStorei)(GL_UNPACK_SKIP_ROWS, 0);
                GL_FUNC(pglPixelStorei)(GL_UNPACK_SKIP_PIXELS, 0);
                restoreUnpackState = true;
            }
        }
    }
#endif

    GL_LOG("glTexSubImage2D GLenum target=%x, GLint level=%d, GLint xoffset=%d, GLint yoffset=%d, GLsizei width=%d, GLsizei height=%d, GLenum format=%x, GLenum type=%x, const GLvoid* pixels=%x", ARG1, ARG2, ARG3, ARG4, ARG5, ARG6, ARG7, ARG8, ARG9);
    GL_FUNC(pglTexSubImage2D)(target, level, xoffset, yoffset, width, height, format, type, pixels);
#ifdef __EMSCRIPTEN__
    if (restoreUnpackState) {
        GL_FUNC(pglPixelStorei)(GL_UNPACK_ALIGNMENT, unpackAlignment);
        GL_FUNC(pglPixelStorei)(GL_UNPACK_ROW_LENGTH, unpackRowLength);
        GL_FUNC(pglPixelStorei)(GL_UNPACK_SKIP_ROWS, unpackSkipRows);
        GL_FUNC(pglPixelStorei)(GL_UNPACK_SKIP_PIXELS, unpackSkipPixels);
    }
#endif
}

// GLAPI void APIENTRY glGetPointerv( GLenum pname, GLvoid **params ) {
void glcommon_glGetPointerv(CPU* cpu) {
    GL_LOG("glGetPointerv GLenum pname=%d, GLvoid **params=%.08x", ARG1, ARG2);
    switch (ARG1) {
    case GL_COLOR_ARRAY_POINTER: cpu->memory->writed(ARG2, cpu->thread->glColorPointer.ptr); break;
    case GL_EDGE_FLAG_ARRAY_POINTER: cpu->memory->writed(ARG2, cpu->thread->glEdgeFlagPointer.ptr); break;
    case GL_INDEX_ARRAY_POINTER: cpu->memory->writed(ARG2, cpu->thread->glIndexPointer.ptr); break;
    case GL_NORMAL_ARRAY_POINTER: cpu->memory->writed(ARG2, cpu->thread->glNormalPointer.ptr); break;
    case GL_TEXTURE_COORD_ARRAY_POINTER:
        cpu->memory->writed(ARG2, getCurrentTexCoordPointer(cpu)->ptr);
        break;
    case GL_VERTEX_ARRAY_POINTER: cpu->memory->writed(ARG2, cpu->thread->glVertextPointer.ptr); break;
    default: 
		klog_fmt("glGetPointerv unknown pname: %d", ARG1);
        cpu->memory->writed(ARG2, 0);
    }
}

// GLAPI void APIENTRY glInterleavedArrays( GLenum format, GLsizei stride, const GLvoid *pointer ) {
void glcommon_glInterleavedArrays(CPU* cpu) {
    GLenum format = ARG1;
    GLsizei stride = ARG2;
    U32 address = ARG3;
    GL_FUNC(pglInterleavedArrays)(format, stride, marshalInterleavedPointer(cpu, format, stride, address));
}

// GLAPI void APIENTRY glReadPixels( GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, GLvoid *pixels ) {
void glcommon_glReadPixels(CPU* cpu) {
    GLsizei width = ARG3;
    GLsizei height = ARG4;
    GLenum format = ARG5;
    GLenum type = ARG6;

    GL_LOG("glReadPixels GLint x=%d, GLint y=%d, GLsizei width=%d, GLsizei height=%d, GLenum format=%d, GLenum type=%d, GLvoid *pixels=%.08x", ARG1, ARG2, ARG3, ARG4, ARG5, ARG6, ARG7);

    MarshalReadWritePackedPixels pixels(cpu, 2, width, height, 1, format, type, ARG7);
    GLvoid* ptr = pixels.getPtr();
    GLint x = ARG1;
    GLint y = ARG2;
#ifdef __EMSCRIPTEN__
    bool blit = !pixels.isPacked() && boxedwine_read_pixels_blit_begin(x, y, width, height, format, type, pixels.getByteLength());
    if (blit) {
        x = 0;
        y = 0;
    }
#endif
#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_MULTI_THREADED)
    if (!pixels.isPacked() && format == GL_RGBA && type == GL_UNSIGNED_BYTE && glReadPixelsTempBufferEnabled()) {
        boxedwine_read_pixels_temp_rgba8(x, y, width, height, format, type, (int)(uintptr_t)ptr, pixels.getByteLength());
    } else
#endif
#ifdef __EMSCRIPTEN__
    if (!pixels.isPacked()) {
        boxedwine_read_pixels_client(x, y, width, height, format, type,
            (int)(uintptr_t)ptr, pixels.getByteLength());
    } else
#endif
    {
        GL_FUNC(pglReadPixels)(x, y, width, height, format, type, ptr);
    }
#ifdef __EMSCRIPTEN__
    if (blit) {
        boxedwine_read_pixels_blit_end((int)(uintptr_t)ptr);
    }
#endif
}

void OPENGL_CALL_TYPE debugMessageCallback(GLenum source, GLenum type, GLuint id, GLenum severity, GLsizei length, const GLchar *message, const void *userParam) {
    klog_fmt("%s", message);
}

void glcommon_glSamplePass(CPU* cpu) {
    if (!ext_glSamplePass)
        kpanic("ext_glSamplePass is NULL");
    {
    GL_FUNC(ext_glSamplePass)(ARG1);
    GL_LOG ("SamplePass GLenum pass=%d", ARG1);
    }
}

void glcommon_glGetError(CPU* cpu) {
    if (cpu->thread->glLastError) {
        EAX = cpu->thread->glLastError;
        cpu->thread->glLastError = 0;
    } else {
        EAX = GL_FUNC(pglGetError)();
    }
}

#define GLX_USE_GL                        1
#define GLX_BUFFER_SIZE                   2
#define GLX_LEVEL                         3
#define GLX_RGBA                          4
#define GLX_DOUBLEBUFFER                  5
#define GLX_STEREO                        6
#define GLX_AUX_BUFFERS                   7
#define GLX_RED_SIZE                      8
#define GLX_GREEN_SIZE                    9
#define GLX_BLUE_SIZE                     10
#define GLX_ALPHA_SIZE                    11
#define GLX_DEPTH_SIZE                    12
#define GLX_STENCIL_SIZE                  13
#define GLX_ACCUM_RED_SIZE                14
#define GLX_ACCUM_GREEN_SIZE              15
#define GLX_ACCUM_BLUE_SIZE               16
#define GLX_ACCUM_ALPHA_SIZE              17

#define GLX_BAD_SCREEN                    1
#define GLX_BAD_ATTRIBUTE                 2
#define GLX_NO_EXTENSION                  3
#define GLX_BAD_VISUAL                    4
#define GLX_BAD_CONTEXT                   5
#define GLX_BAD_VALUE                     6
#define GLX_BAD_ENUM                      7

#include "../x11/x11.h"

/*
 * Tokens for glXChooseVisual and glXGetConfig:
 */
#define GLX_USE_GL		1
#define GLX_BUFFER_SIZE		2
#define GLX_LEVEL		3
#define GLX_RGBA		4
#define GLX_DOUBLEBUFFER	5
#define GLX_STEREO		6
#define GLX_AUX_BUFFERS		7
#define GLX_RED_SIZE		8
#define GLX_GREEN_SIZE		9
#define GLX_BLUE_SIZE		10
#define GLX_ALPHA_SIZE		11
#define GLX_DEPTH_SIZE		12
#define GLX_STENCIL_SIZE	13
#define GLX_ACCUM_RED_SIZE	14
#define GLX_ACCUM_GREEN_SIZE	15
#define GLX_ACCUM_BLUE_SIZE	16
#define GLX_ACCUM_ALPHA_SIZE	17

#define GLX_DONT_CARE                     0xFFFFFFFF

 /*
  * Error codes returned by glXGetConfig:
  */
#define GLX_BAD_SCREEN		1
#define GLX_BAD_ATTRIBUTE	2
#define GLX_NO_EXTENSION	3
#define GLX_BAD_VISUAL		4
#define GLX_BAD_CONTEXT		5
#define GLX_BAD_VALUE       	6
#define GLX_BAD_ENUM		7


  /*
   * GLX 1.1 and later:
   */
#define GLX_VENDOR		1
#define GLX_VERSION		2
#define GLX_EXTENSIONS 		3


   /*
    * GLX 1.3 and later:
    */
#define GLX_CONFIG_CAVEAT		0x20
#define GLX_DONT_CARE			0xFFFFFFFF
#define GLX_X_VISUAL_TYPE		0x22
#define GLX_TRANSPARENT_TYPE		0x23
#define GLX_TRANSPARENT_INDEX_VALUE	0x24
#define GLX_TRANSPARENT_RED_VALUE	0x25
#define GLX_TRANSPARENT_GREEN_VALUE	0x26
#define GLX_TRANSPARENT_BLUE_VALUE	0x27
#define GLX_TRANSPARENT_ALPHA_VALUE	0x28
#define GLX_WINDOW_BIT			0x00000001
#define GLX_PIXMAP_BIT			0x00000002
#define GLX_PBUFFER_BIT			0x00000004
#define GLX_AUX_BUFFERS_BIT		0x00000010
#define GLX_FRONT_LEFT_BUFFER_BIT	0x00000001
#define GLX_FRONT_RIGHT_BUFFER_BIT	0x00000002
#define GLX_BACK_LEFT_BUFFER_BIT	0x00000004
#define GLX_BACK_RIGHT_BUFFER_BIT	0x00000008
#define GLX_DEPTH_BUFFER_BIT		0x00000020
#define GLX_STENCIL_BUFFER_BIT		0x00000040
#define GLX_ACCUM_BUFFER_BIT		0x00000080
#define GLX_NONE			0x8000
#define GLX_SLOW_CONFIG			0x8001
#define GLX_TRUE_COLOR			0x8002
#define GLX_DIRECT_COLOR		0x8003
#define GLX_PSEUDO_COLOR		0x8004
#define GLX_STATIC_COLOR		0x8005
#define GLX_GRAY_SCALE			0x8006
#define GLX_STATIC_GRAY			0x8007
#define GLX_TRANSPARENT_RGB		0x8008
#define GLX_TRANSPARENT_INDEX		0x8009
#define GLX_VISUAL_ID			0x800B
#define GLX_SCREEN			0x800C
#define GLX_NON_CONFORMANT_CONFIG	0x800D
#define GLX_DRAWABLE_TYPE		0x8010
#define GLX_RENDER_TYPE			0x8011
#define GLX_X_RENDERABLE		0x8012
#define GLX_FBCONFIG_ID			0x8013
#define GLX_RGBA_TYPE			0x8014
#define GLX_COLOR_INDEX_TYPE		0x8015
#define GLX_MAX_PBUFFER_WIDTH		0x8016
#define GLX_MAX_PBUFFER_HEIGHT		0x8017
#define GLX_MAX_PBUFFER_PIXELS		0x8018
#define GLX_PRESERVED_CONTENTS		0x801B
#define GLX_LARGEST_PBUFFER		0x801C
#define GLX_WIDTH			0x801D
#define GLX_HEIGHT			0x801E
#define GLX_EVENT_MASK			0x801F
#define GLX_DAMAGED			0x8020
#define GLX_SAVED			0x8021
#define GLX_WINDOW			0x8022
#define GLX_PBUFFER			0x8023
#define GLX_PBUFFER_HEIGHT              0x8040
#define GLX_PBUFFER_WIDTH               0x8041
#define GLX_RGBA_BIT			0x00000001
#define GLX_COLOR_INDEX_BIT		0x00000002
#define GLX_PBUFFER_CLOBBER_MASK	0x08000000

#define GLX_CONTEXT_MAJOR_VERSION_ARB 0x2091
#define GLX_CONTEXT_MINOR_VERSION_ARB 0x2092
#define GLX_CONTEXT_FLAGS_ARB 0x2094
#define GLX_CONTEXT_PROFILE_MASK_ARB 0x9126
#define GLX_FRAMEBUFFER_SRGB_CAPABLE_EXT  0x20B2
#define GLX_FLOAT_COMPONENTS_NV           0x20B0

    /*
     * GLX 1.4 and later:
     */
#define GLX_SAMPLE_BUFFERS              0x186a0 /*100000*/
#define GLX_SAMPLES                     0x186a1 /*100001*/

// XVisualInfo* pglXChooseVisual(Display* dpy, int screen, int* attribList) {
void gl_common_XChooseVisual(CPU* cpu) {
    KThread* thread = cpu->thread;
    KMemory* memory = cpu->memory;
    XServer* server = XServer::getServer();
    U32 bpp = KNativeSystem::getScreen()->screenBpp();
    U32 address = ARG3;
    U32 value;

    U32 colorType = PF_COLOR_TYPE_NOTSET;
    //U32 cRedBits = 0;
    //U32 cGreenBits = 0;
    //U32 cBlueBits = 0;
    //U32 cAlphaBits = 0;
    //U32 cAccumBits = 0;
    //U32 cDepthBits = 0;
    //U32 cStencilBits = 0;
    bool doubleBuffer = false;

    while ((value = cpu->memory->readd(address))) {
        if (value == GLX_RGBA) {
            colorType = K_PFD_TYPE_RGBA;
        } else if (value == GLX_DOUBLEBUFFER) {
            doubleBuffer = true;
        } 
        else {
            kpanic_fmt("gl_common_XChooseVisual unhandled attribute %d", value);
        }
        address += 4;
    }    

    CLXFBConfigPtr foundCfg = server->getFbConfig(1);
    S32 foundPoints = -100;

    server->iterateFbConfigs([doubleBuffer, colorType, bpp, &foundCfg, &foundPoints](const CLXFBConfigPtr& cfg) {
        S32 points = 0;

        if (cfg->glPixelFormat->pf.dwFlags & K_PFD_SWAP_COPY) {
            return true;
        }
        if (cfg->glPixelFormat->pf.cRedBits > 8) {
            return true;
        }        
        if (!(cfg->glPixelFormat->pf.dwFlags & K_PFD_DRAW_TO_WINDOW)) {
            return true;
        }
        if (cfg->depth != bpp) {
            return true;
        }
        if ((cfg->glPixelFormat->id & PIXEL_FORMAT_NATIVE_INDEX_MASK)) {
            points++;
        }
        bool isDoubleBuffer = (cfg->glPixelFormat->pf.dwFlags & K_PFD_DOUBLEBUFFER) != 0;
        if (isDoubleBuffer != doubleBuffer) {
            return true;
        }
        if (colorType != PF_COLOR_TYPE_NOTSET && colorType != cfg->glPixelFormat->pf.iPixelType) {
            return true;
        }        
        if (cfg->glPixelFormat->pf.cAuxBuffers) {
            points++;
        }
        if (cfg->glPixelFormat->pf.cAccumBits) {
            points++;
        }
        if (cfg->glPixelFormat->pf.cStencilBits) {
            points--;
        }
        if (cfg->glPixelFormat->pf.cAlphaBits) {
            points--;
        }
        if (points > foundPoints) {
            foundPoints = points;
            foundCfg = cfg;
        }
        return true;
        });

    U32 visualId = 0;
    
    if (foundCfg) {
        visualId = foundCfg->visualId;
    }
    if (!visualId) {
        EAX = 0;
        return;
    }
    U32 result = thread->process->alloc(thread, sizeof(XVisualInfo));
    bool found = false;
    Display::iterateVisuals(thread, ARG1, [&memory, result, &found, visualId](S32 screenIndex, U32 visualAddress, Depth* depth, Visual* visual) {
        if (visual->visualid == visualId) {
            XVisualInfo visualInfo;
            visualInfo.set(screenIndex, visualAddress, depth->depth, visual);
            visualInfo.write(memory, result);
            found = true;
            return false;
        }
        return true;
        });

    if (found) {
        EAX = result;
    } else {
        thread->process->free(result);
        EAX = 0;
    }
}

// GLXContext glXCreateContext(Display* dpy, XVisualInfo* vis, GLXContext shareList, Bool direct) {
void gl_common_XCreateContext(CPU* cpu) {    
    KThread* thread = cpu->thread;
    KMemory* memory = cpu->memory;
    U32 shareList = ARG3;
    XVisualInfo info;
    info.read(memory, ARG2);
    U32 pixelFormatId = memory->readd(info.visual); // pixel format index is in visual.ext_data (first member)
    KOpenGLPtr gl = KNativeSystem::getOpenGL();
    GLPixelFormatPtr format = gl->getFormat(pixelFormatId);
    EAX = format ? gl->glCreateContext(thread, format, 0, 0, 0, 0, shareList) : 0;
}

// void glXDestroyContext(Display* dpy, GLXContext ctx) {
void gl_common_XDestroyContext(CPU* cpu) {      
    KNativeSystem::getOpenGL()->glDestroyContext(cpu->thread, ARG2);
}

// Bool glXMakeCurrent(Display* dpy, GLXDrawable drawable, GLXContext ctx) {
void gl_common_XMakeCurrent(CPU* cpu) {
    KThread* thread = cpu->thread;
    XServer* server = XServer::getServer();
    XDrawablePtr d = server->getDrawable(ARG2);
    U32 ctx = ARG3;

    if ((!ctx && ARG2) || (ctx && !d)) {
        EAX = False;
        return;
    }    
    if (KNativeSystem::getOpenGL()->glMakeCurrent(thread, d, ctx)) {
        thread->currentContext = ctx;
        thread->currentDrawable = ARG2;
        thread->currentReadDrawable = ARG2;
        EAX = True;
    } else {
        EAX = False;
    }
}

// void pglXCopyContext(Display* dpy, GLXContext src, GLXContext dst, unsigned long mask)
void gl_common_XCopyContext(CPU* cpu) {
    kpanic("glXCopyContext");
}

// Bool glXQueryVersion(Display* dpy, int* maj, int* min)
void gl_common_XQueryVersion(CPU* cpu) {
    cpu->memory->writed(ARG2, 1);
    cpu->memory->writed(ARG3, 3);
    EAX = True;
}

// Bool glXIsDirect(Display* dpy, GLXContext ctx)
void gl_common_XIsDirect(CPU* cpu) {
    EAX = True;
}

// GLXContext glXGetCurrentContext(void)
void gl_common_XGetCurrentContext(CPU* cpu) {
    EAX = cpu->thread->currentContext;
}

// GLXDrawable glXGetCurrentDrawable(void)
void gl_common_XGetCurrentDrawable(CPU* cpu) {
    EAX = cpu->thread->currentDrawable;
}

// const char* glXQueryExtensionsString(Display* dpy, int screen)
void gl_common_XQueryExtensionsString(CPU* cpu) {
    KThread* thread = cpu->thread;
    if (thread->process->glxStringExtensions) {
        EAX = thread->process->glxStringExtensions;
    } else {
        const char* s = "GLX_ARB_multisample GLX_SGIX_fbconfig GLX_ARB_create_context GLX_ARB_create_context_profile WGL_ARB_create_context_profile GLX_ARB_create_context_no_error";
        thread->process->glxStringExtensions = thread->process->alloc(thread, (U32)strlen(s) + 1);
        thread->memory->memcpy(thread->process->glxStringExtensions, s, (U32)strlen(s) + 1);
        EAX = thread->process->glxStringExtensions;
    }
}

// const char* glXQueryServerString(Display* dpy, int screen, int name)
void gl_common_XQueryServerString(CPU* cpu) {
    kpanic("glXQueryServerString");
}

// const char* glXGetClientString(Display* dpy, int name)
void gl_common_XGetClientString(CPU* cpu) {
    kpanic("glXGetClientString");
}

// GLXFBConfig* glXChooseFBConfig(Display* dpy, int screen, const int* attribList, int* nitems)
void gl_common_XChooseFBConfig(CPU* cpu) {
    KThread* thread = cpu->thread;
    KMemory* memory = cpu->memory;
    XServer* server = XServer::getServer();

    //U32 count = 0;
    //U32 screen = ARG2;

    //U32 colorType = PF_COLOR_TYPE_NOTSET;
    U32 bufferSize = 0;
    U32 cAlphaBits = 0;
    U32 cDepthBits = 0;
    U32 cStencilBits = 0;
    U32 cRedBits = 0;
    U32 cBlueBits = 0;
    U32 cGreenBits = 0;
    U32 cAuxBits = 0;
    U32 doubleBuffer = GLX_DONT_CARE;
    U32 sampleBuffers = 0;
    U32 samples = 0;
    U32 drawableType = 0;
    U32 renderType = 0;
    U32 address = ARG3;
    U32 value;

    while ((value = cpu->memory->readd(address))) {
        if (value == GLX_BUFFER_SIZE) {
            bufferSize = cpu->memory->readd(address + 4);
            address += 4;
        } else if (value == GLX_ALPHA_SIZE) {
            cAlphaBits = cpu->memory->readd(address + 4);
            address += 4;
        } else if (value == GLX_DEPTH_SIZE) {
            cDepthBits = cpu->memory->readd(address + 4);
            address += 4;
        } else if (value == GLX_STENCIL_SIZE) {
            cStencilBits = cpu->memory->readd(address + 4);
            address += 4;
        } else if (value == GLX_AUX_BUFFERS) {
            cAuxBits = cpu->memory->readd(address + 4);
            address += 4;
        } else if (value == GLX_RED_SIZE) {
            cRedBits = cpu->memory->readd(address + 4);
            address += 4;
        } else if (value == GLX_GREEN_SIZE) {
            cGreenBits = cpu->memory->readd(address + 4);
            address += 4;
        } else if (value == GLX_BLUE_SIZE) {
            cBlueBits = cpu->memory->readd(address + 4);
            address += 4;
        } else if (value == GLX_DOUBLEBUFFER) {
            doubleBuffer = cpu->memory->readd(address + 4);
            address += 4;
        } else if (value == 100000/*GLX_SAMPLE_BUFFERS_ARB*/) {
            sampleBuffers = cpu->memory->readd(address + 4);
            address += 4;
        } else if (value == 100001/*GLX_SAMPLES_ARB*/) {
            samples = cpu->memory->readd(address + 4);
            address += 4;
        } else if (value == 0x8010/*GLX_DRAWABLE_TYPE*/) {
            drawableType = cpu->memory->readd(address + 4);
            address += 4;
        } else if (value == 0x8011/*GLX_RENDER_TYPE*/) {
            renderType = cpu->memory->readd(address + 4);
            address += 4;
        } else {
            kpanic_fmt("gl_common_XChooseFBConfig unhandled attribute %d", value);
        }
        address += 4;
    }

    std::vector<CLXFBConfigPtr> foundCfgs;
    server->iterateFbConfigs([=, &foundCfgs](const CLXFBConfigPtr& cfg) {
        U32 availableDrawableTypes = 0;
        if (cfg->glPixelFormat->pf.dwFlags & K_PFD_DRAW_TO_WINDOW) {
            availableDrawableTypes |= GLX_WINDOW_BIT;
        }
        if (cfg->glPixelFormat->pf.dwFlags & K_PFD_DRAW_TO_BITMAP) {
            availableDrawableTypes |= GLX_PIXMAP_BIT;
        }
        if (cfg->glPixelFormat->pbuffer) {
            availableDrawableTypes |= GLX_PBUFFER_BIT;
        }
        if (drawableType && (availableDrawableTypes & drawableType) != drawableType) {
            return true;
        }
        U32 availableRenderType = cfg->glPixelFormat->pf.iPixelType == K_PFD_TYPE_RGBA ? GLX_RGBA_BIT : GLX_COLOR_INDEX_BIT;
        if (renderType && (availableRenderType & renderType) != renderType) {
            return true;
        }
        if (samples && samples > cfg->glPixelFormat->samples) {
            return true;
        }
        if (sampleBuffers && sampleBuffers > (U32)cfg->glPixelFormat->sampleBuffers) {
            return true;
        }
        if (cAuxBits && cAuxBits > cfg->glPixelFormat->pf.cAuxBuffers) {
            return true;
        }
        if (doubleBuffer != GLX_DONT_CARE) {
            bool hasDoubleBuffer = (cfg->glPixelFormat->pf.dwFlags & K_PFD_DOUBLEBUFFER) != 0;
            bool wantsDoubleBuffer = doubleBuffer != 0;
            if (hasDoubleBuffer != wantsDoubleBuffer) {
                return true;
            }
        }
        if (cStencilBits && cStencilBits > cfg->glPixelFormat->pf.cStencilBits) {
            return true;
        }
        if (cDepthBits && cDepthBits > cfg->glPixelFormat->pf.cDepthBits) {
            return true;
        }
        if (cAlphaBits && cAlphaBits > cfg->glPixelFormat->pf.cAlphaBits) {
            return true;
        }
        if (cRedBits && cRedBits > cfg->glPixelFormat->pf.cRedBits) {
            return true;
        }
        if (cGreenBits && cGreenBits > cfg->glPixelFormat->pf.cGreenBits) {
            return true;
        }
        if (cBlueBits && cBlueBits > cfg->glPixelFormat->pf.cBlueBits) {
            return true;
        }
        if (bufferSize && bufferSize > cfg->glPixelFormat->depth) {
            return true;
        }
        foundCfgs.push_back(cfg);
        return true;
        });
    std::sort(foundCfgs.begin(), foundCfgs.end(), [=](const CLXFBConfigPtr& a, const CLXFBConfigPtr& b) {
        if (a->glPixelFormat->depth != b->glPixelFormat->depth) {
            return a->glPixelFormat->depth < b->glPixelFormat->depth;
        }
        if (doubleBuffer == GLX_DONT_CARE) {
            bool doubleA = (a->glPixelFormat->pf.dwFlags & K_PFD_DOUBLEBUFFER) != 0;
            bool doubleB = (b->glPixelFormat->pf.dwFlags & K_PFD_DOUBLEBUFFER) != 0;

            if (doubleA != doubleB) {
                // single buffer should come first
                return !doubleA;
            }
        }
        if (a->glPixelFormat->pf.cAuxBuffers != b->glPixelFormat->pf.cAuxBuffers) {
            return a->glPixelFormat->pf.cAuxBuffers < b->glPixelFormat->pf.cAuxBuffers;
        }
        if (a->glPixelFormat->pf.cDepthBits != b->glPixelFormat->pf.cDepthBits) {
            return a->glPixelFormat->pf.cDepthBits > b->glPixelFormat->pf.cDepthBits;
        }
        if (a->glPixelFormat->pf.cStencilBits != b->glPixelFormat->pf.cStencilBits) {
            return a->glPixelFormat->pf.cStencilBits < b->glPixelFormat->pf.cStencilBits;
        }
        return a->fbId < b->fbId;
        });
    memory->writed(ARG4, (U32)foundCfgs.size());

    U32 resultAddress = thread->process->alloc(thread, (U32)foundCfgs.size() * 4); // list of ids
    EAX = resultAddress;

    for (auto& cfg : foundCfgs) {
        memory->writed(resultAddress, cfg->fbId);
        resultAddress += 4;
    }
}

// int glXGetFBConfigAttrib(Display* dpy, GLXFBConfig config, int attribute, int* value)
void gl_common_XGetFBConfigAttrib(CPU* cpu) {
    KMemory* memory = cpu->memory;
    XServer* server = XServer::getServer();
    U32 attribute = ARG3;
    U32 configId = ARG2;
    CLXFBConfigPtr cfg = server->getFbConfig(configId);

    if (!cfg) {
        EAX = BadValue;
        return;
    }
    switch (attribute) {
    case GLX_DOUBLEBUFFER:
        memory->writed(ARG4, (cfg->glPixelFormat->pf.dwFlags & K_PFD_DOUBLEBUFFER) ? True : False);
        break;
    case GLX_STEREO:
        memory->writed(ARG4, (cfg->glPixelFormat->pf.dwFlags & K_PFD_STEREO) ? True : False);
        break;
    case GLX_FBCONFIG_ID:
        memory->writed(ARG4, cfg->fbId);
        break;
    case GLX_VISUAL_ID:
        memory->writed(ARG4, cfg->visualId);
        break;
    case GLX_X_RENDERABLE:
        memory->writed(ARG4, True);
        break;
    case GLX_CONFIG_CAVEAT:
        memory->writed(ARG4, (cfg->glPixelFormat->pf.dwFlags & K_PFD_GENERIC_FORMAT) ? GLX_SLOW_CONFIG : GLX_NONE);
        break;
    case GLX_DRAWABLE_TYPE:
    {
        U32 result = 0;
        if (cfg->glPixelFormat->pf.dwFlags & K_PFD_DRAW_TO_WINDOW) {
            result |= GLX_WINDOW_BIT;
        }
        if (cfg->glPixelFormat->pf.dwFlags & K_PFD_DRAW_TO_BITMAP) {
            result |= GLX_PIXMAP_BIT;
        }
        if (cfg->glPixelFormat->pbuffer) {
            result |= GLX_PBUFFER_BIT;
        }
        memory->writed(ARG4, result);
        break;
    }
    case GLX_RENDER_TYPE:
        if (cfg->glPixelFormat->pf.iPixelType == K_PFD_TYPE_RGBA) {
            memory->writed(ARG4, GLX_RGBA_BIT);
        } else if (cfg->glPixelFormat->pf.iPixelType == K_PFD_TYPE_COLORINDEX) {
            memory->writed(ARG4, GLX_COLOR_INDEX_BIT);
        } else {
            kpanic_fmt("gl_common_XGetFBConfigAttrib unhandled GLX_RENDER_TYPE %hhx", cfg->glPixelFormat->pf.iPixelType);
        }
        break;
    case GLX_BUFFER_SIZE:
        memory->writed(ARG4, cfg->glPixelFormat->pf.cColorBits);
        break;
    case GLX_RED_SIZE:
        memory->writed(ARG4, cfg->glPixelFormat->pf.cRedBits);
        break;
    case GLX_GREEN_SIZE:
        memory->writed(ARG4, cfg->glPixelFormat->pf.cGreenBits);
        break;
    case GLX_BLUE_SIZE:
        memory->writed(ARG4, cfg->glPixelFormat->pf.cBlueBits);
        break;
    case GLX_ALPHA_SIZE:
        memory->writed(ARG4, cfg->glPixelFormat->pf.cAlphaBits);
        break;
    case GLX_ACCUM_RED_SIZE:
        memory->writed(ARG4, cfg->glPixelFormat->pf.cAccumRedBits);
        break;
    case GLX_ACCUM_BLUE_SIZE:
        memory->writed(ARG4, cfg->glPixelFormat->pf.cAccumBlueBits);
        break;
    case GLX_ACCUM_GREEN_SIZE:
        memory->writed(ARG4, cfg->glPixelFormat->pf.cAccumGreenBits);
        break;
    case GLX_ACCUM_ALPHA_SIZE:
        memory->writed(ARG4, cfg->glPixelFormat->pf.cAccumAlphaBits);
        break;
    case GLX_AUX_BUFFERS:
        memory->writed(ARG4, cfg->glPixelFormat->pf.cAuxBuffers);
        break;
    case GLX_DEPTH_SIZE:
        memory->writed(ARG4, cfg->glPixelFormat->pf.cDepthBits);
        break;
    case GLX_STENCIL_SIZE:
        memory->writed(ARG4, cfg->glPixelFormat->pf.cStencilBits);
        break;
    case GLX_TRANSPARENT_TYPE:
        memory->writed(ARG4, GLX_NONE);
        break;
    case GLX_MAX_PBUFFER_PIXELS:
        memory->writed(ARG4, cfg->glPixelFormat->pbufferMaxPixels);
        break;
    case GLX_MAX_PBUFFER_WIDTH:
        memory->writed(ARG4, cfg->glPixelFormat->pbufferMaxWidth);
        break;
    case GLX_MAX_PBUFFER_HEIGHT:
        memory->writed(ARG4, cfg->glPixelFormat->pbufferMaxHeight);
        break;
    case GLX_SAMPLE_BUFFERS:
        memory->writed(ARG4, cfg->glPixelFormat->sampleBuffers);
        break;
    case GLX_SAMPLES:
        memory->writed(ARG4, cfg->glPixelFormat->samples);
        break;
    case GLX_FRAMEBUFFER_SRGB_CAPABLE_EXT:
    case GLX_TRANSPARENT_INDEX_VALUE:
    case GLX_TRANSPARENT_RED_VALUE:
    case GLX_TRANSPARENT_GREEN_VALUE:
    case GLX_TRANSPARENT_BLUE_VALUE:
    case GLX_TRANSPARENT_ALPHA_VALUE:
    case GLX_FLOAT_COMPONENTS_NV:
        EAX = 1;
        return;
    default:
        kpanic_fmt("gl_common_XGetFBConfigAttrib attribute not handled: %x", attribute);
    }
    EAX = Success;

}

// GLXFBConfig* glXGetFBConfigs(Display* dpy, int screen, int* nelements)
void gl_common_XGetFBConfigs(CPU* cpu) {
    KThread* thread = cpu->thread;
    KMemory* memory = cpu->memory;
    XServer* server = XServer::getServer();

    U32 resultAddress = thread->process->alloc(thread, server->getFbConfigCount() * 4); // list of ids
    EAX = resultAddress;
    
    server->iterateFbConfigs([memory, &resultAddress](const CLXFBConfigPtr& cfg) {
        memory->writed(resultAddress, cfg->fbId);
        resultAddress += 4;
        return true;
        });
    memory->writed(ARG3, server->getFbConfigCount());
}

// XVisualInfo* glXGetVisualFromFBConfig(Display* dpy, GLXFBConfig config)
void gl_common_XGetVisualFromFBConfig(CPU* cpu) {
    KThread* thread = cpu->thread;
    KMemory* memory = cpu->memory;
    XServer* server = XServer::getServer();
    CLXFBConfigPtr cfg = server->getFbConfig(ARG2);
    if (!cfg) {
        EAX = 0;
        return;
    }
    U32 visualInfoAddress = thread->process->alloc(thread, sizeof(XVisualInfo));
    VisualPtr vis = server->getVisual(cfg->visualId);
    XVisualInfo info;
    U32 visAddress = 0;

    Display::iterateVisuals(thread, ARG1, [&cfg, &visAddress](S32 screenIndex, U32 visualAddress, Depth* depth, Visual* visual) {
        if (visual->visualid == cfg->visualId) {
            visAddress = visualAddress;
        }
        return true;
        });
    if (!visAddress) {
        EAX = 0;
        return;
    }
    info.set(0, visAddress, cfg->depth, vis.get());
    info.write(memory, visualInfoAddress);
    EAX = visualInfoAddress;    
}

// GLXPbuffer glXCreatePbuffer(Display* dpy, GLXFBConfig config, const int* attribList)
void gl_common_XCreatePbuffer(CPU* cpu) {
    KThread* thread = cpu->thread;
    XServer* server = XServer::getServer();
    CLXFBConfigPtr cfg = server->getFbConfig(ARG2);
    if (!cfg || !cfg->glPixelFormat->pbuffer) {
        EAX = 0;
        return;
    }

    U32 width = 0;
    U32 height = 0;
    bool largest = false;
    bool preservedContents = false;
    U32 eventMask = 0;
    U32 attribList = ARG3;
    while (attribList) {
        U32 attribute = cpu->memory->readd(attribList);
        attribList += 4;
        if (!attribute) {
            break;
        }
        U32 value = cpu->memory->readd(attribList);
        attribList += 4;
        switch (attribute) {
        case GLX_PBUFFER_WIDTH:
            width = value;
            break;
        case GLX_PBUFFER_HEIGHT:
            height = value;
            break;
        case GLX_LARGEST_PBUFFER:
            largest = value != 0;
            break;
        case GLX_PRESERVED_CONTENTS:
            preservedContents = value != 0;
            break;
        case GLX_EVENT_MASK:
            eventMask = value;
            break;
        default:
            kwarn_fmt("glXCreatePbuffer unsupported attribute %x", attribute);
            EAX = 0;
            return;
        }
    }
    if (!width || !height) {
        EAX = 0;
        return;
    }

    const GLPixelFormatPtr& format = cfg->glPixelFormat;
    if (format->pbufferMaxWidth && width > format->pbufferMaxWidth) {
        if (!largest) {
            EAX = 0;
            return;
        }
        width = format->pbufferMaxWidth;
    }
    if (format->pbufferMaxHeight && height > format->pbufferMaxHeight) {
        if (!largest) {
            EAX = 0;
            return;
        }
        height = format->pbufferMaxHeight;
    }
    if (format->pbufferMaxPixels && (U64)width * height > format->pbufferMaxPixels) {
        if (!largest) {
            EAX = 0;
            return;
        }
        U32 allowedHeight = format->pbufferMaxPixels / width;
        if (!allowedHeight) {
            width = std::min(width, format->pbufferMaxPixels);
            allowedHeight = 1;
        }
        height = std::min(height, allowedHeight);
    }

    VisualPtr visual = server->getVisual(cfg->visualId);
    if (!visual) {
        EAX = 0;
        return;
    }
    XPBufferPtr pbuffer = server->createNewPBuffer(width, height, cfg->depth, visual, cfg->fbId, preservedContents, eventMask);
    if (!KNativeSystem::getOpenGL()->glCreatePbuffer(thread, pbuffer, cfg)) {
        server->removePBuffer(pbuffer->id);
        EAX = 0;
        return;
    }
    EAX = pbuffer->id;
}

// void glXDestroyPbuffer(Display* dpy, GLXPbuffer pbuf)
void gl_common_XDestroyPbuffer(CPU* cpu) {
    KThread* thread = cpu->thread;
    XServer* server = XServer::getServer();
    XPBufferPtr pbuffer = server->getPBuffer(ARG2);
    if (!pbuffer) {
        return;
    }
    if (thread->currentDrawable == pbuffer->id) {
        if (KNativeSystem::getOpenGL()->glMakeCurrent(thread, nullptr, 0)) {
            thread->currentContext = 0;
            thread->currentDrawable = 0;
            thread->currentReadDrawable = 0;
        }
    }
    KNativeSystem::getOpenGL()->glDestroyPbuffer(thread, pbuffer);
    server->removePBuffer(pbuffer->id);
}

// void glXQueryDrawable(Display* dpy, GLXDrawable draw, int attribute, unsigned int* value)
void gl_common_XQueryDrawable(CPU* cpu) {
    XDrawablePtr drawable = XServer::getServer()->getDrawable(ARG2);
    if (!drawable) {
        return;
    }
    U32 value = 0;
    switch (ARG3) {
    case GLX_WIDTH:
        value = drawable->width();
        break;
    case GLX_HEIGHT:
        value = drawable->height();
        break;
    case GLX_FBCONFIG_ID:
        if (drawable->isPBuffer) {
            value = std::static_pointer_cast<XPBuffer>(drawable)->fbConfigId;
        }
        break;
    case GLX_PRESERVED_CONTENTS:
        if (drawable->isPBuffer) {
            value = std::static_pointer_cast<XPBuffer>(drawable)->preservedContents;
        }
        break;
    case GLX_EVENT_MASK:
        if (drawable->isPBuffer) {
            value = std::static_pointer_cast<XPBuffer>(drawable)->eventMask;
        }
        break;
    default:
        kwarn_fmt("glXQueryDrawable unsupported attribute %x", ARG3);
        return;
    }
    cpu->memory->writed(ARG4, value);
}

// GLXContext glXCreateNewContext(Display* dpy, GLXFBConfig config, int renderType, GLXContext shareList, Bool direct)
void gl_common_XCreateNewContext(CPU* cpu) {
    CLXFBConfigPtr cfg = XServer::getServer()->getFbConfig(ARG2);
    if (!cfg || (ARG3 != GLX_RGBA_TYPE && ARG3 != GLX_COLOR_INDEX_TYPE)) {
        EAX = 0;
        return;
    }
    if ((ARG3 == GLX_RGBA_TYPE) != (cfg->glPixelFormat->pf.iPixelType == K_PFD_TYPE_RGBA)) {
        EAX = 0;
        return;
    }
    EAX = KNativeSystem::getOpenGL()->glCreateContext(cpu->thread, cfg->glPixelFormat, 0, 0, 0, 0, ARG4);
}

// Bool glXMakeContextCurrent(Display* dpy, GLXDrawable draw, GLXDrawable read, GLXContext ctx)
void gl_common_XMakeContextCurrent(CPU* cpu) {
    U32 draw = ARG2;
    U32 read = ARG3;
    U32 ctx = ARG4;
    if ((!ctx && (draw || read)) || (ctx && (!draw || !read)) || read != draw) {
        EAX = False;
        return;
    }

    KThread* thread = cpu->thread;
    XServer* server = XServer::getServer();
    XDrawablePtr d = server->getDrawable(draw);

    if (ctx && !d) {
        EAX = False;
        return;
    }
    if (KNativeSystem::getOpenGL()->glMakeCurrent(thread, d, ctx)) {
        thread->currentContext = ctx;
        thread->currentDrawable = draw;
        thread->currentReadDrawable = read;
        EAX = True;
    } else {
        EAX = False;
    }
}

// GLXPixmap glXCreatePixmap(Display* dpy, GLXFBConfig config, Pixmap pixmap, const int* attrib_list)
void gl_common_XCreatePixmap(CPU* cpu) {
    XServer* server = XServer::getServer();
    CLXFBConfigPtr cfg = server->getFbConfig(ARG2);
    XPixmapPtr pixmap = server->getPixmap(ARG3);
    if (!cfg || !pixmap) {
        EAX = 0;
        return;
    }
    if (ARG4) {
        // not set by wine
        kpanic("gl_common_XCreatePixmap attrib_list not implemented");
    }
    pixmap->isOpenGL = true;
    EAX = ARG3; // the return must be a drawable, if we need config, maybe store on the actual pixmap
}

// void glXDestroyPixmap(Display* dpy, GLXPixmap pixmap)
void gl_common_XDestroyPixmap(CPU* cpu) {
    // no memory was allocated in gl_common_XCreatePixmap
    XServer* server = XServer::getServer();
    XPixmapPtr pixmap = server->getPixmap(ARG2);
    if (pixmap) {
        pixmap->isOpenGL = false;
    }
}

// GLXWindow glXCreateWindow(Display* dpy, GLXFBConfig config, Window win, const int* attrib_list)
void gl_common_XCreateWindow(CPU* cpu) {
    KThread* thread = cpu->thread;
    XServer* server = XServer::getServer();
    CLXFBConfigPtr cfg = server->getFbConfig(ARG2);
    XWindowPtr win = server->getWindow(ARG3);
    if (!cfg || !win) {
        EAX = 0;
        return;
    }
    if (ARG4) {
        // not set by wine
        kpanic("gl_common_XCreateWindow attrib_list not implemented");
    }
    win->isOpenGL = true;
    KNativeSystem::getOpenGL()->glCreateWindow(thread, win, cfg);    
    EAX = win->id;
}

// void glXDestroyWindow(Display* dpy, GLXWindow win)
void gl_common_XDestroyWindow(CPU* cpu) {
    KThread* thread = cpu->thread;
    XServer* server = XServer::getServer();
    XWindowPtr win = server->getWindow(ARG2);
    if (win) {
        KNativeSystem::getOpenGL()->glDestroyWindow(thread, win);
        win->isOpenGL = false;
    }
}

// GLXContext glXCreateContextAttribsARB(Display* dpy, GLXFBConfig config, GLXContext share_context, Bool direct, const int* attrib_list)
void gl_common_XCreateContextAttribsARB(CPU* cpu) {
    KThread* thread = cpu->thread;
    KMemory* memory = cpu->memory;
    XServer* server = XServer::getServer();
    CLXFBConfigPtr cfg = server->getFbConfig(ARG2);
    if (!cfg) {
        EAX = 0;
        return;
    }
    U32 share_context = ARG3;
    //U32 direct = ARG4;
    U32 attribList = ARG5;
    U32 major = 0;
    U32 minor = 0;
    U32 flags = 0;
    U32 profile = 0;

    while (true) {
        U32 attrib = memory->readd(attribList);
        attribList += 4;
        if (!attrib) {
            break;
        }
        switch (attrib) {
        case GLX_CONTEXT_MAJOR_VERSION_ARB:
            major = memory->readd(attribList);
            attribList += 4;
            break;
        case GLX_CONTEXT_MINOR_VERSION_ARB:
            minor = memory->readd(attribList);
            attribList += 4;
            break;
        case GLX_CONTEXT_FLAGS_ARB:
            flags = memory->readd(attribList);
            attribList += 4;
            break;
        case GLX_CONTEXT_PROFILE_MASK_ARB:
            profile = memory->readd(attribList);
            attribList += 4;
            break;
        default:
            kpanic_fmt("gl_common_XCreateContextAttribsARB unhandled attribute %x", attrib);
        }
    }
    EAX = KNativeSystem::getOpenGL()->glCreateContext(thread, cfg->glPixelFormat, major, minor, profile, flags, share_context);
}

// void glXSwapIntervalEXT(Display* dpy, GLXDrawable drawable, int interval)
void gl_common_XSwapIntervalEXT(CPU* cpu) {
    kpanic("glXSwapIntervalEXT");
}

// void glXSwapBuffers(Display* dpy, GLXDrawable drawable) 
void gl_common_XSwapBuffers(CPU* cpu) {
    KThread* thread = cpu->thread;
    XServer* server = XServer::getServer();
    XDrawablePtr d = server->getDrawable(ARG2);
    if (!d) {
        EAX = BadDrawable;
        return;
    }
    KNativeSystem::getOpenGL()->glSwapBuffers(thread, d);
}

// create variables to hold standard opengl calls like glClear
#undef GL_FUNCTION
#define GL_FUNCTION(func, RET, PARAMS, ARGS, PRE, POST, LOG) gl##func##_func pgl##func;

#undef GL_FUNCTION_FMT
#define GL_FUNCTION_FMT(func, RET, PARAMS, ARGS, PRE, POST, LOG) gl##func##_func pgl##func;

#undef GL_FUNCTION_CUSTOM
#define GL_FUNCTION_CUSTOM(func, RET, PARAMS) gl##func##_func pgl##func;

#undef GL_EXT_FUNCTION
#define GL_EXT_FUNCTION(func, RET, PARAMS)

#include "glfunctions.h"

// create the functions that will make the OpenGL call, these will be assigned into gl_callback
#undef GL_FUNCTION
#define GL_FUNCTION(func, RET, PARAMS, ARGS, PRE, POST, LOG) void glcommon_gl##func(CPU* cpu) { PRE GL_FUNC(pgl##func)ARGS; POST; GL_LOG_NO_FMT LOG;} 

#undef GL_FUNCTION_FMT
#define GL_FUNCTION_FMT(func, RET, PARAMS, ARGS, PRE, POST, LOG) void glcommon_gl##func(CPU* cpu) { PRE GL_FUNC(pgl##func)ARGS; POST; GL_LOG LOG;} 

#undef GL_FUNCTION_CUSTOM
#define GL_FUNCTION_CUSTOM(func, RET, PARAMS)

#undef GL_EXT_FUNCTION
#define GL_EXT_FUNCTION(func, RET, PARAMS) void glcommon_gl##func(CPU* cpu);

#include "glfunctions.h"

static Int99Callback gl_callback[GL_FUNC_COUNT];
static_assert(GL_FUNC_COUNT > kEglQueryString, "GL_FUNC_COUNT must include EGL int99 callbacks");

Int99Callback* int99Callback;
U32 int99CallbackSize;
void gl_init_egl_callbacks(Int99Callback* gl_callback);

#if defined(__EMSCRIPTEN__)
static void glcommon_unsupportedEmscriptenGL(CPU* cpu) {
    EAX = 0;
}
#endif

void gl_init(BString allowExtensions) {
    int99Callback=gl_callback;
    int99CallbackSize=GL_FUNC_COUNT;
    glExt = allowExtensions;

#undef GL_FUNCTION
#define GL_FUNCTION(func, RET, PARAMS, ARGS, PRE, POST, LOG) gl_callback[func] = glcommon_gl##func;

#undef GL_FUNCTION_FMT
#define GL_FUNCTION_FMT(func, RET, PARAMS, ARGS, PRE, POST, LOG) gl_callback[func] = glcommon_gl##func;

#undef GL_FUNCTION_CUSTOM
#define GL_FUNCTION_CUSTOM(func, RET, PARAMS) gl_callback[func] = glcommon_gl##func;

#undef GL_EXT_FUNCTION
#ifdef __EMSCRIPTEN__
#define GL_EXT_FUNCTION(func, RET, PARAMS) gl_callback[func] = boxedwineIsUnsupportedEmscriptenGLProcAddress("gl" #func) ? glcommon_unsupportedEmscriptenGL : glcommon_gl##func;
#else
#define GL_EXT_FUNCTION(func, RET, PARAMS) gl_callback[func] = glcommon_gl##func;
#endif

#include "glfunctions.h"      

    gl_callback[kXCreateContext] = gl_common_XCreateContext;
    gl_callback[kXDestroyContext] = gl_common_XDestroyContext;
    gl_callback[kXMakeCurrent] = gl_common_XMakeCurrent;

    gl_callback[kXChooseVisual] = gl_common_XChooseVisual;
    gl_callback[kXCopyContext] = gl_common_XCopyContext;
    gl_callback[kXQueryVersion] = gl_common_XQueryVersion;
    gl_callback[kXIsDirect] = gl_common_XIsDirect;
    gl_callback[kXGetCurrentContext] = gl_common_XGetCurrentContext;
    gl_callback[kXGetCurrentDrawable] = gl_common_XGetCurrentDrawable;
    gl_callback[kXQueryExtensionsString] = gl_common_XQueryExtensionsString;
    gl_callback[kXQueryServerString] = gl_common_XQueryServerString;
    gl_callback[kXGetClientString] = gl_common_XGetClientString;
    gl_callback[kXChooseFBConfig] = gl_common_XChooseFBConfig;
    gl_callback[kXGetFBConfigAttrib] = gl_common_XGetFBConfigAttrib;
    gl_callback[kXGetFBConfigs] = gl_common_XGetFBConfigs;
    gl_callback[kXGetVisualFromFBConfig] = gl_common_XGetVisualFromFBConfig;
    gl_callback[kXCreatePbuffer] = gl_common_XCreatePbuffer;
    gl_callback[kXDestroyPbuffer] = gl_common_XDestroyPbuffer;
    gl_callback[kXQueryDrawable] = gl_common_XQueryDrawable;
    gl_callback[kXCreateNewContext] = gl_common_XCreateNewContext;
    gl_callback[kXMakeContextCurrent] = gl_common_XMakeContextCurrent;
    gl_callback[kXCreatePixmap] = gl_common_XCreatePixmap;
    gl_callback[kXDestroyPixmap] = gl_common_XDestroyPixmap;
    gl_callback[kXCreateWindow] = gl_common_XCreateWindow;
    gl_callback[kXDestroyWindow] = gl_common_XDestroyWindow;
    gl_callback[kXCreateContextAttribsARB] = gl_common_XCreateContextAttribsARB;
    gl_callback[kXSwapIntervalEXT] = gl_common_XSwapIntervalEXT;
    gl_callback[kXSwapBuffers] = gl_common_XSwapBuffers;
    gl_callback[kGlProcAddressAvailable] = glcommon_glProcAddressAvailable;
    gl_init_egl_callbacks(gl_callback);
}

#else
Int99Callback* int99Callback;
U32 int99CallbackSize;
void gl_init() {
    int99CallbackSize=0;
}
#endif

#if defined(BOXEDWINE_OPENGL) && defined(__EMSCRIPTEN__)
static bool isUnsupportedEmscriptenGlIndex(U32 index) {
#undef GL_FUNCTION
#define GL_FUNCTION(func, RET, PARAMS, ARGS, PRE, POST, LOG)
#undef GL_FUNCTION_FMT
#define GL_FUNCTION_FMT(func, RET, PARAMS, ARGS, PRE, POST, LOG)
#undef GL_FUNCTION_CUSTOM
#define GL_FUNCTION_CUSTOM(func, RET, PARAMS)
#undef GL_EXT_FUNCTION
#define GL_EXT_FUNCTION(func, RET, PARAMS) if (index == func && boxedwineIsUnsupportedEmscriptenGLProcAddress("gl" #func)) return true;

#include "glfunctions_ext.h"

    return false;
}
#endif

#if defined(BOXEDWINE_OPENGL) && defined(__EMSCRIPTEN__) && defined(BOXEDWINE_WEBGL_COUNTERS)
#include "glCounters.h"

static GLCallCounters glCallCounters;

void glcommon_recordWebGLContextChange() {
    glCallCounters.record(GLCallCounters::contextChanges);
}

extern "C" EMSCRIPTEN_KEEPALIVE unsigned boxedwine_gl_counter_version() {
    return 1;
}

extern "C" EMSCRIPTEN_KEEPALIVE unsigned boxedwine_gl_counter_count() {
    return GLCallCounters::count;
}

extern "C" EMSCRIPTEN_KEEPALIVE const char* boxedwine_gl_counter_name(unsigned index) {
    return GLCallCounters::name(index);
}

extern "C" EMSCRIPTEN_KEEPALIVE std::uint64_t boxedwine_gl_counter_get(unsigned index) {
    return glCallCounters.get(index);
}
#endif

#if defined(BOXEDWINE_OPENGL) && defined(__EMSCRIPTEN__)
EM_JS(void, boxedwine_restore_transfer_framebuffers_js, (), {
    var gl = typeof GLctx !== 'undefined' && GLctx;
    if (!gl || typeof gl.blitFramebuffer !== 'function') {
        return;
    }
    var read = gl.getParameter(0x8CAA); // READ_FRAMEBUFFER_BINDING
    var draw = gl.getParameter(0x8CA6); // DRAW_FRAMEBUFFER_BINDING
    var buffer = gl.getParameter(0x0C02); // READ_BUFFER, belonging to read
    if (read !== draw) {
        // Compositing can leave the driver's bindings different from WebGL's
        // exposed bindings. Reapply both without yielding between this and the
        // copy or readback; separate guest GL calls can straddle a browser frame.
        gl.bindFramebuffer(0x8D40, null); // FRAMEBUFFER
        gl.bindFramebuffer(0x8CA8, read); // READ_FRAMEBUFFER
        gl.bindFramebuffer(0x8CA9, draw); // DRAW_FRAMEBUFFER
    }
    // A readBuffer call after compositing can update the wrong backend FBO.
    // Rebinding alone does not repair that per-FBO state. Preserve the exposed
    // selection (including NONE) instead of using the thread's last GL call.
    gl.readBuffer(buffer);
});
#endif

static void callOpenGLCallback(CPU* cpu, U32 index) {
#if defined(BOXEDWINE_OPENGL) && defined(__EMSCRIPTEN__)
    if (index == BlitFramebuffer || index == BlitFramebufferEXT || index == ReadPixels) {
        boxedwine_restore_transfer_framebuffers_js();
    }
#endif
#if defined(BOXEDWINE_OPENGL) && defined(__EMSCRIPTEN__) && defined(BOXEDWINE_WEBGL_COUNTERS)
    glCallCounters.record(index);
#endif
    int99Callback[index](cpu);
}

#if defined(BOXEDWINE_OPENGL) && defined(__EMSCRIPTEN__) && defined(BOXEDWINE_MULTI_THREADED)
static bool useThreadWebGLCanvas() {
    const char* value = getenv("BOXEDWINE_WEBGL_THREAD_CANVAS");
    return !value || !value[0] || value[0] != '0';
}
#endif

#if defined(BOXEDWINE_OPENGL) && defined(__EMSCRIPTEN__)
static bool isThreadWebGLControlCallback(U32 index) {
    switch (index) {
    case kXCreateContext:
    case kXDestroyContext:
    case kXMakeCurrent:
    case kXCopyContext:
    case kXQueryVersion:
    case kXIsDirect:
    case kXGetCurrentContext:
    case kXGetCurrentDrawable:
    case kXQueryExtensionsString:
    case kXQueryServerString:
    case kXGetClientString:
    case kXChooseFBConfig:
    case kXGetFBConfigAttrib:
    case kXGetFBConfigs:
    case kXGetVisualFromFBConfig:
    case kXCreatePbuffer:
    case kXDestroyPbuffer:
    case kXQueryDrawable:
    case kXCreateNewContext:
    case kXMakeContextCurrent:
    case kXCreatePixmap:
    case kXDestroyPixmap:
    case kXCreateWindow:
    case kXDestroyWindow:
    case kXCreateContextAttribsARB:
    case kXSwapIntervalEXT:
    case kXSwapBuffers:
    case kGlProcAddressAvailable:
    case kEglGetDisplay:
    case kEglInitialize:
    case kEglTerminate:
    case kEglQueryString:
    case kEglGetConfigs:
    case kEglChooseConfig:
    case kEglGetConfigAttrib:
    case kEglBindAPI:
    case kEglCreateContext:
    case kEglDestroyContext:
    case kEglCreateWindowSurface:
    case kEglCreatePbufferSurface:
    case kEglDestroySurface:
    case kEglMakeCurrent:
    case kEglSwapBuffers:
    case kEglSwapInterval:
    case kEglGetCurrentContext:
    case kEglGetCurrentSurface:
    case kEglGetCurrentDisplay:
    case kEglQuerySurface:
    case kEglGetError:
    case kEglReleaseThread:
    case kEglWaitGL:
    case kEglWaitNative:
    case kEglCopyBuffers:
    case kEglSurfaceAttrib:
    case kEglBindTexImage:
    case kEglReleaseTexImage:
    case kEglCreateSync:
    case kEglDestroySync:
    case kEglClientWaitSync:
    case kEglGetSyncAttrib:
    case kEglWaitSync:
    case kEglCreateImage:
    case kEglDestroyImage:
    case kEglCreatePbufferFromClientBuffer:
    case kEglCreatePixmapSurface:
    case kEglCreatePlatformPixmapSurface:
    case kEglCreatePlatformWindowSurface:
    case kEglGetPlatformDisplay:
    case kEglQueryAPI:
    case kEglQueryContext:
    case kEglWaitClient:
        return true;
    default:
        return false;
    }
}
#endif

#if defined(BOXEDWINE_OPENGL) && defined(__EMSCRIPTEN__) && defined(BOXEDWINE_MULTI_THREADED)
static bool glCanRunOnCurrentThread(U32 index) {
    if (isMainthread() || emscripten_webgl_get_current_context()) {
        return true;
    }
    if (!useThreadWebGLCanvas()) {
        return false;
    }
    return isThreadWebGLControlCallback(index);
}
#endif

static void callOpenGLWithCurrentContext(CPU* cpu, U32 index) {
#if defined(BOXEDWINE_OPENGL) && defined(__EMSCRIPTEN__)
#ifdef BOXEDWINE_MULTI_THREADED
    if (isMainthread()) {
#endif
        // ST guest threads and MT calls dispatched to the UI thread share
        // WebGL's current binding. Another guest can rebind or clear it.
        // Keep binding/lifetime controls callable even if an old context is gone.
        // With no guest context there is nothing to restore. In particular,
        // callback-only CPU tests must not bootstrap SDL without a screen.
        if (cpu->thread->currentContext
                && (!isThreadWebGLControlCallback(index) || index == kXSwapBuffers || index == kEglSwapBuffers)
                && !KNativeSystem::getOpenGL()->glRestoreCurrentContext(cpu->thread)) {
            if (index == kEglSwapBuffers) {
                cpu->thread->eglLastError = 0x3006; // EGL_BAD_CONTEXT
            } else {
                cpu->thread->glLastError = index == GetError ? 0 : GL_INVALID_OPERATION;
            }
            // glGetError must report the failed restore too; returning zero
            // here would turn a missing host context into apparent success.
            EAX = index == GetError ? GL_INVALID_OPERATION : 0;
            return;
        }
#ifdef BOXEDWINE_MULTI_THREADED
    }
#endif
#endif
    callOpenGLCallback(cpu, index);
}

void callOpenGL(CPU* cpu, U32 index) {
    // a GL call between clock reads (e.g. polling a fence) is real work, not a clock spin
    cpu->thread->clockSpin.count = 0;
#ifdef BOXEDWINE_OPENGL
    //KNativeWindow::getNativeWindow()->preOpenGLCall(index);
#ifdef __EMSCRIPTEN__
    if (isUnsupportedEmscriptenGlIndex(index)) {
        EAX = 0;
        return;
    }
#endif
    if (index < int99CallbackSize && int99Callback[index]) {
        cpu->thread->marshalIndex = 0;

#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_MULTI_THREADED)
        if (!glCanRunOnCurrentThread(index)) {
#ifdef BOXEDWINE_WEBGL_COUNTERS
            glCallCounters.record(GLCallCounters::mainThreadDispatches);
#endif
            sdlDispatch([cpu, index]() -> U32 {
                // Pixel/array marshaling may fault in guest pages. Those
                // paths consult the current guest thread even on the UI
                // host thread that owns this WebGL context.
                ChangeThread currentThread(cpu->thread);
                callOpenGLWithCurrentContext(cpu, index);
                return 0;
                });
            return;
        }
#endif
        callOpenGLWithCurrentContext(cpu, index);
    } else
#endif
{
        kpanic_fmt("Uknown int 99 call: %d", index);
    }
}
