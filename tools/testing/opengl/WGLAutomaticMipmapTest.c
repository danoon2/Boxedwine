/* Desktop compatibility extension used by Cities in Motion. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <GL/gl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GL_GENERATE_MIPMAP_SGIS 0x8191
static FILE* report;
static int failures;

static void require(int ok, const char* label) {
    if (!ok) {
        fprintf(report, "FAIL %s (Windows error %lu)\n", label, GetLastError());
        fclose(report);
        exit(2);
    }
}

static void check_levels(int channel, const char* label) {
    for (int level = 1; level <= 2; level++) {
        GLint width = 0, height = 0;
        const int size = 4 >> level;
        GLubyte pixels[4 * 4] = {0};
        glGetTexLevelParameteriv(GL_TEXTURE_2D, level, GL_TEXTURE_WIDTH, &width);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, level, GL_TEXTURE_HEIGHT, &height);
        require(width == size && height == size, "derived mipmap dimensions");
        glGetTexImage(GL_TEXTURE_2D, level, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        int ok = glGetError() == GL_NO_ERROR;
        for (int i = 0; i < size * size; i++) {
            for (int c = 0; c < 4; c++) {
                ok &= pixels[i * 4 + c] == ((c == channel || c == 3) ? 255 : 0);
            }
        }
        fprintf(report, "%s %s level %d\n", ok ? "PASS" : "FAIL", label, level);
        failures += !ok;
    }
}

int main(int argc, char** argv) {
    report = fopen(argc > 1 ? argv[1] : "automatic-mipmap.log", "w");
    if (!report) return 2;
    WNDCLASSA wc = {0};
    wc.style = CS_OWNDC;
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = GetModuleHandle(NULL);
    wc.lpszClassName = "AutomaticMipmapTest";
    require(RegisterClassA(&wc) != 0, "RegisterClass");
    HWND window = CreateWindowA(wc.lpszClassName, "Automatic mipmap test",
        WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, NULL, NULL, wc.hInstance, NULL);
    require(window != NULL, "CreateWindow");
    HDC dc = GetDC(window);
    PIXELFORMATDESCRIPTOR pfd = {0};
    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    int format = ChoosePixelFormat(dc, &pfd);
    require(format && SetPixelFormat(dc, format, &pfd), "SetPixelFormat");
    HGLRC context = wglCreateContext(dc);
    require(context && wglMakeCurrent(dc, context), "wglMakeCurrent");
    const char* extensions = (const char*)glGetString(GL_EXTENSIONS);
    const char* name = "GL_SGIS_generate_mipmap";
    const char* at = extensions ? strstr(extensions, name) : NULL;
    int advertised = at && (at == extensions || at[-1] == ' ') &&
        (at[strlen(name)] == '\0' || at[strlen(name)] == ' ');
    fprintf(report, "%s extension advertised\n", advertised ? "PASS" : "FAIL");
    failures += !advertised;
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_GENERATE_MIPMAP_SGIS, GL_TRUE);
    for (int channel = 0; channel < 3; channel++) {
        GLubyte pixels[4 * 4 * 4] = {0};
        for (int i = 0; i < 16; i++) {
            pixels[i * 4 + channel] = 255;
            pixels[i * 4 + 3] = 255;
        }
        if (channel == 0) {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        } else {
            if (channel == 2) glTexParameteri(GL_TEXTURE_2D, GL_GENERATE_MIPMAP_SGIS, GL_FALSE);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        }
        check_levels(channel == 2 ? 1 : channel,
            channel == 0 ? "upload generates mipmaps" :
            channel == 1 ? "update regenerates mipmaps" : "disabled generation preserves mipmaps");
    }
    glDeleteTextures(1, &texture);
    wglMakeCurrent(NULL, NULL);
    wglDeleteContext(context);
    ReleaseDC(window, dc);
    DestroyWindow(window);
    fprintf(report, "%s automatic mipmap (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    fclose(report);
    return failures ? 1 : 0;
}
