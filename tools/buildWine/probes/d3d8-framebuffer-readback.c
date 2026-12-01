/* Build: i686-w64-mingw32-gcc -O2 -Wall -Wextra this.c -o probe.exe -ld3d8 -lgdi32 -luser32
 * Check RGB channel order and row orientation before and after Present, plus
 * odd-width render targets whose row pitch can exceed their packed pixels.
 * The separate GDI result window exposes success to the automation recorder.
 */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d8.h>
#include <stdio.h>

static unsigned failures, checks;
static int ok(HRESULT hr, const char *name) {
    ++checks;
    if (SUCCEEDED(hr)) return 1;
    printf("FAIL %s hr=%08lx\n",name,(unsigned long)hr);++failures;return 0;
}
static void inspect(IDirect3DSurface8 *surface, D3DFORMAT format, unsigned width, unsigned height, const char *label) {
    D3DLOCKED_RECT lock;
    const unsigned xs[4]={1,width-2,1,width-2}, ys[4]={1,1,height-2,height-2};
    const DWORD colors[4]={0x00ff0000,0x0000ff00,0x000000ff,0x00ffffff};
    const WORD packed[4]={0xf800,0x07e0,0x001f,0xffff};
    unsigned i;
    if (!ok(IDirect3DSurface8_LockRect(surface,&lock,NULL,D3DLOCK_READONLY),"LockRect")) return;
    for(i=0;i<4;++i) {
        DWORD actual,expected;
        const BYTE *row=(const BYTE*)lock.pBits+ys[i]*lock.Pitch;
        actual=format==D3DFMT_R5G6B5?((const WORD*)row)[xs[i]]:((const DWORD*)row)[xs[i]]&0xffffff;
        expected=format==D3DFMT_R5G6B5?packed[i]:colors[i];++checks;
        if(actual!=expected) {++failures;printf("FAIL %s format=%u corner=%u got=%08lx expected=%08lx pitch=%d\n",label,format,i,(unsigned long)actual,(unsigned long)expected,lock.Pitch);}
    }
    ok(IDirect3DSurface8_UnlockRect(surface),"UnlockRect");
}
static void clear_pattern(IDirect3DDevice8 *device,unsigned width,unsigned height) {
    D3DRECT rects[4]={{0,0,width/2,height/2},{width/2,0,width,height/2},{0,height/2,width/2,height},{width/2,height/2,width,height}};
    const DWORD colors[4]={0xffff0000,0xff00ff00,0xff0000ff,0xffffffff};unsigned i;
    for(i=0;i<4;++i)ok(IDirect3DDevice8_Clear(device,1,&rects[i],D3DCLEAR_TARGET,colors[i],1,0),"Clear");
}
static LRESULT CALLBACK proc(HWND wnd,UINT msg,WPARAM wp,LPARAM lp) {
    if(msg==WM_PAINT){PAINTSTRUCT ps;HDC dc=BeginPaint(wnd,&ps);HBRUSH brush=CreateSolidBrush(failures?RGB(210,20,20):RGB(20,190,50));FillRect(dc,&ps.rcPaint,brush);DeleteObject(brush);EndPaint(wnd,&ps);return 0;}
    if(msg==WM_CLOSE||(msg==WM_KEYDOWN&&wp==VK_ESCAPE)){DestroyWindow(wnd);PostQuitMessage(0);return 0;}
    return DefWindowProcA(wnd,msg,wp,lp);
}
int main(void) {
    WNDCLASSA wc={0};D3DPRESENT_PARAMETERS pp={0};IDirect3D8 *d3d;IDirect3DDevice8 *device=NULL;IDirect3DSurface8 *back=NULL,*surface=NULL;MSG msg;
    const D3DFORMAT formats[]={D3DFMT_A8R8G8B8,D3DFMT_X8R8G8B8,D3DFMT_R5G6B5};unsigned i;
    wc.lpfnWndProc=proc;wc.hInstance=GetModuleHandleA(NULL);wc.lpszClassName="FramebufferReadbackProbe";RegisterClassA(&wc);
    HWND window=CreateWindowA(wc.lpszClassName,"Framebuffer readback probe",WS_POPUP,0,0,640,480,NULL,NULL,wc.hInstance,NULL);ShowWindow(window,SW_SHOW);
    d3d=Direct3DCreate8(D3D_SDK_VERSION);if(!d3d){printf("FAIL Direct3DCreate8\n");return 1;}
    pp.BackBufferWidth=640;pp.BackBufferHeight=480;pp.BackBufferFormat=D3DFMT_X8R8G8B8;pp.BackBufferCount=1;pp.SwapEffect=D3DSWAPEFFECT_COPY;pp.hDeviceWindow=window;pp.Flags=D3DPRESENTFLAG_LOCKABLE_BACKBUFFER;pp.Windowed=FALSE;
    if(!ok(IDirect3D8_CreateDevice(d3d,0,D3DDEVTYPE_HAL,window,D3DCREATE_SOFTWARE_VERTEXPROCESSING,&pp,&device),"CreateDevice"))goto done;
    if(!ok(IDirect3DDevice8_GetBackBuffer(device,0,D3DBACKBUFFER_TYPE_MONO,&back),"GetBackBuffer"))goto done;
    clear_pattern(device,640,480);inspect(back,D3DFMT_X8R8G8B8,640,480,"backbuffer");
    ok(IDirect3DDevice8_Present(device,NULL,NULL,NULL,NULL),"Present");
    if(ok(IDirect3DDevice8_CreateImageSurface(device,640,480,D3DFMT_A8R8G8B8,&surface),"Create front image")) {
        if(ok(IDirect3DDevice8_GetFrontBuffer(device,surface),"GetFrontBuffer"))inspect(surface,D3DFMT_A8R8G8B8,640,480,"frontbuffer");
        IDirect3DSurface8_Release(surface);surface=NULL;
    }
    for(i=0;i<3;++i) {
        if(!ok(IDirect3DDevice8_CreateRenderTarget(device,67,49,formats[i],D3DMULTISAMPLE_NONE,TRUE,&surface),"CreateRenderTarget"))continue;
        if(ok(IDirect3DDevice8_SetRenderTarget(device,surface,NULL),"SetRenderTarget")) {
            clear_pattern(device,67,49);inspect(surface,formats[i],67,49,"render-target");
        }
        ok(IDirect3DDevice8_SetRenderTarget(device,back,NULL),"Restore target");IDirect3DSurface8_Release(surface);surface=NULL;
    }
done:
    if(surface)IDirect3DSurface8_Release(surface);
    if(back)IDirect3DSurface8_Release(back);
    if(device)IDirect3DDevice8_Release(device);
    IDirect3D8_Release(d3d);
    printf("FRAMEBUFFER_READBACK_%s checks=%u failures=%u\n",failures?"FAIL":"PASS",checks,failures);fflush(stdout);
    DestroyWindow(window);
    window=CreateWindowA(wc.lpszClassName,"Framebuffer readback result",WS_POPUP,0,0,640,480,NULL,NULL,wc.hInstance,NULL);
    ShowWindow(window,SW_SHOW);SetForegroundWindow(window);SetFocus(window);InvalidateRect(window,NULL,TRUE);UpdateWindow(window);
    while(GetMessageA(&msg,NULL,0,0)>0){TranslateMessage(&msg);DispatchMessageA(&msg);}return failures?1:0;
}
