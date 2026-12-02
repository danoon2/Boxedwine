/* ARB pointer handles on macOS must preserve the guest's zero/no-program ID. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static FILE* report;
static unsigned checks;
static PFNGLCREATEPROGRAMOBJECTARBPROC create_program;
static PFNGLCREATESHADEROBJECTARBPROC create_shader;
static PFNGLSHADERSOURCEARBPROC shader_source;
static PFNGLCOMPILESHADERARBPROC compile_shader;
static PFNGLATTACHOBJECTARBPROC attach_object;
static PFNGLLINKPROGRAMARBPROC link_program;
static PFNGLUSEPROGRAMOBJECTARBPROC use_program;
static PFNGLGETHANDLEARBPROC get_handle;
static PFNGLGETOBJECTPARAMETERIVARBPROC get_parameter;
static PFNGLDELETEOBJECTARBPROC delete_object;

static void require(int ok, const char* label) {
    if (!ok) {
        fprintf(report, "FAIL %s (Windows error %lu)\n", label, GetLastError());
        fclose(report);
        exit(2);
    }
}

static void check(int ok, const char* label) {
    require(ok, label);
    checks++;
    fprintf(report, "PASS %s\n", label);
    fflush(report);
}

#define LOAD(variable, name) do { \
    PROC address = wglGetProcAddress(name); \
    require(address != NULL, name); \
    memcpy(&variable, &address, sizeof(variable)); \
} while (0)

static int object_type(GLhandleARB handle, GLint type) {
    GLint actual = 0;
    get_parameter(handle, GL_OBJECT_TYPE_ARB, &actual);
    return actual == type && glGetError() == GL_NO_ERROR;
}

static int draw_pixel(int red, int green, int blue) {
    GLubyte pixel[4] = {0};
    glClear(GL_COLOR_BUFFER_BIT);
    glColor3f(0.0f, 1.0f, 0.0f);
    glBegin(GL_QUADS);
    glVertex2f(-1.0f, -1.0f);
    glVertex2f(1.0f, -1.0f);
    glVertex2f(1.0f, 1.0f);
    glVertex2f(-1.0f, 1.0f);
    glEnd();
    glReadPixels(8, 8, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    GLenum error = glGetError();
    fprintf(report, "pixel=%u,%u,%u,%u expected=%d,%d,%d error=0x%x\n",
        pixel[0], pixel[1], pixel[2], pixel[3], red, green, blue, error);
    return pixel[0] == red && pixel[1] == green && pixel[2] == blue &&
        error == GL_NO_ERROR;
}

int main(int argc, char** argv) {
    report = fopen(argc > 1 ? argv[1] : "arb-shader-handles.log", "w");
    if (!report) return 2;
    WNDCLASSA wc = {0};
    wc.style = CS_OWNDC;
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = GetModuleHandle(NULL);
    wc.lpszClassName = "ARBShaderHandleTest";
    require(RegisterClassA(&wc) != 0, "RegisterClass");
    HWND window = CreateWindowA(wc.lpszClassName, "ARB shader handle test",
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
    LOAD(create_program, "glCreateProgramObjectARB");
    LOAD(create_shader, "glCreateShaderObjectARB");
    LOAD(shader_source, "glShaderSourceARB");
    LOAD(compile_shader, "glCompileShaderARB");
    LOAD(attach_object, "glAttachObjectARB");
    LOAD(link_program, "glLinkProgramARB");
    LOAD(use_program, "glUseProgramObjectARB");
    LOAD(get_handle, "glGetHandleARB");
    LOAD(get_parameter, "glGetObjectParameterivARB");
    LOAD(delete_object, "glDeleteObjectARB");

    GLhandleARB program = create_program();
    /* Fail before exercising growth on the old, heap-corrupting implementation. */
    check(program != 0, "first program has a nonzero handle");
    check(get_handle(GL_PROGRAM_OBJECT_ARB) == 0 && glGetError() == GL_NO_ERROR,
        "no current program remains zero after allocation");
    GLhandleARB shader = create_shader(GL_FRAGMENT_SHADER_ARB);
    check(shader != 0 && shader != program && object_type(shader, GL_SHADER_OBJECT_ARB),
        "shader has a distinct nonzero handle");
    const GLcharARB* source = "#version 110\nvoid main() { gl_FragColor = vec4(1.0, 0.0, 1.0, 1.0); }\n";
    shader_source(shader, 1, &source, NULL);
    compile_shader(shader);
    GLint status = 0;
    get_parameter(shader, GL_OBJECT_COMPILE_STATUS_ARB, &status);
    require(status != 0, "compile fragment shader");
    attach_object(program, shader);
    link_program(program);
    get_parameter(program, GL_OBJECT_LINK_STATUS_ARB, &status);
    check(status != 0 && glGetError() == GL_NO_ERROR, "link ARB program");
    glViewport(0, 0, 16, 16);
    use_program(program);
    require(glGetError() == GL_NO_ERROR, "select ARB program");
    check(get_handle(GL_PROGRAM_OBJECT_ARB) == program && draw_pixel(255, 0, 255),
        "selected shader renders magenta");
    use_program(0);
    check(get_handle(GL_PROGRAM_OBJECT_ARB) == 0 && draw_pixel(0, 255, 0),
        "zero disables shader and restores fixed-function green");

    /* Cross both 1024 and 2048 entries while retaining a linked program. */
    enum { COUNT = 2050 };
    GLhandleARB handles[COUNT];
    for (int i = 0; i < COUNT; i++) {
        handles[i] = create_program();
        require(handles[i] != 0 && handles[i] != program && handles[i] != shader,
            "nonzero unique handle during table growth");
        for (int j = 0; j < i; j++) require(handles[j] != handles[i], "unique live program handles");
    }
    for (int i = 0; i < COUNT; i++) {
        require(object_type(handles[i], GL_PROGRAM_OBJECT_ARB), "preserved object after table growth");
    }
    check(object_type(program, GL_PROGRAM_OBJECT_ARB) && object_type(shader, GL_SHADER_OBJECT_ARB),
        "table growth preserves all 2052 live handles");
    use_program(program);
    check(get_handle(GL_PROGRAM_OBJECT_ARB) == program && draw_pixel(255, 0, 255),
        "original shader still renders after growth");
    use_program(0);
    check(get_handle(GL_PROGRAM_OBJECT_ARB) == 0 && draw_pixel(0, 255, 0),
        "zero still disables shader after growth");
    for (int i = 0; i < COUNT; i++) delete_object(handles[i]);
    GLhandleARB replacement = create_program();
    check(replacement != 0 && replacement != program && replacement != shader &&
        object_type(replacement, GL_PROGRAM_OBJECT_ARB), "deleted table slots can be reused");
    delete_object(replacement);
    require(glGetError() == GL_NO_ERROR, "delete replacement program");
    delete_object(program);
    require(glGetError() == GL_NO_ERROR, "delete original program");
    delete_object(shader);
    require(glGetError() == GL_NO_ERROR, "delete original shader");
    check(get_handle(GL_PROGRAM_OBJECT_ARB) == 0 && glGetError() == GL_NO_ERROR,
        "object cleanup leaves no current program");
    wglMakeCurrent(NULL, NULL);
    wglDeleteContext(context);
    ReleaseDC(window, dc);
    DestroyWindow(window);
    fprintf(report, "PASS ARB shader handles (%u checks)\n", checks);
    fclose(report);
    return 0;
}
