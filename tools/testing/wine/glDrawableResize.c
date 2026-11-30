#include <windows.h>
#include <GL/gl.h>
#include <stdio.h>
static int frame(HDC dc, int width, int height, int channel) {
    unsigned char pixel[4] = {0};
    glViewport(0, 0, width, height);
    glClearColor(channel == 0, channel == 1, channel == 2, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glReadPixels(width - 1, height - 1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    int valid = pixel[channel] == 255;
    SwapBuffers(dc);
    return valid;
}
int main(void) {
    WNDCLASSA cls = {0}; cls.style = CS_OWNDC; cls.lpfnWndProc = DefWindowProcA;
    cls.hInstance = GetModuleHandleA(NULL); cls.lpszClassName = "BoxedwineResizeProbe";
    if (!RegisterClassA(&cls)) return 10;
    HWND window = CreateWindowA(cls.lpszClassName, "GL resize probe", WS_POPUP | WS_VISIBLE,
        0, 0, 640, 480, NULL, NULL, cls.hInstance, NULL);
    HDC dc = GetDC(window); PIXELFORMATDESCRIPTOR pfd = {0};
    pfd.nSize = sizeof(pfd); pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA; pfd.cColorBits = 24; pfd.cDepthBits = 24;
    int format = ChoosePixelFormat(dc, &pfd);
    if (!format || !SetPixelFormat(dc, format, &pfd)) return 11;
    HGLRC context = wglCreateContext(dc);
    if (!context || !wglMakeCurrent(dc, context)) return 12;
    if (!frame(dc, 640, 480, 0)) return 13;
    SetWindowPos(window, NULL, 0, 0, 800, 600, SWP_NOZORDER | SWP_NOMOVE);
    /* Do not rebind the context. Allow the browser's next swap to synchronize
       the window size, then verify the newly exposed corner of the buffer. */
    frame(dc, 800, 600, 1);
    if (!frame(dc, 800, 600, 1)) {puts("GL resize probe: FAIL growing drawable"); return 14;}
    SetWindowPos(window, NULL, 0, 0, 640, 480, SWP_NOZORDER | SWP_NOMOVE);
    frame(dc, 640, 480, 2);
    if (!frame(dc, 640, 480, 2)) {puts("GL resize probe: FAIL shrinking drawable"); return 15;}
    puts("GL resize probe: PASS resized without rebinding");
    return 0;
}
