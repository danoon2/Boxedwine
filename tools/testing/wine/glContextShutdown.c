#include <windows.h>
#include <GL/gl.h>
#include <stdio.h>

/* Leave two contexts alive when the guest exits. Browser teardown must not
 * delete an aliased SDL/EGL context twice or abort before reporting success. */
int main(void) {
    WNDCLASSA cls = {0};
    cls.style = CS_OWNDC;
    cls.lpfnWndProc = DefWindowProcA;
    cls.hInstance = GetModuleHandleA(NULL);
    cls.lpszClassName = "BoxedwineGLShutdownProbe";
    if (!RegisterClassA(&cls)) return 10;

    HWND window = CreateWindowA(cls.lpszClassName, "GL shutdown probe",
        WS_POPUP | WS_VISIBLE, 0, 0, 320, 240, NULL, NULL, cls.hInstance, NULL);
    if (!window) return 11;
    HDC dc = GetDC(window);
    PIXELFORMATDESCRIPTOR pfd = {0};
    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 24;
    pfd.cDepthBits = 24;
    pfd.iLayerType = PFD_MAIN_PLANE;
    int format = ChoosePixelFormat(dc, &pfd);
    if (!format || !SetPixelFormat(dc, format, &pfd)) return 12;

    HGLRC first = wglCreateContext(dc), second = wglCreateContext(dc);
    if (!first || !second) return 13;
    if (!wglMakeCurrent(dc, first)) return 14;
    glClearColor(1, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    SwapBuffers(dc);
    if (!wglMakeCurrent(dc, second)) return 15;
    glClearColor(0, 1, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    SwapBuffers(dc);
    printf("GL shutdown probe: two live contexts, exiting normally\n");
    fflush(stdout);
    return 0;
}
