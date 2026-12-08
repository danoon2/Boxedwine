/* Flood fill must compare RGB colors independently of unused 32-bit DIB bits. */
#include <windows.h>
#include <stdio.h>

static unsigned int checks, failures;

static void check_fill(unsigned int alpha, UINT type, BOOL bitfields)
{
    struct { BITMAPINFOHEADER header; DWORD masks[3]; } info = {0};
    HDC dc = CreateCompatibleDC(NULL);
    HBITMAP bitmap, old_bitmap;
    HBRUSH brush = CreateSolidBrush(RGB(0,128,0)), old_brush;
    DWORD *bits;
    COLORREF sky, ground;
    BOOL filled;
    int x, y;

    info.header.biSize = sizeof(info.header);
    info.header.biWidth = 32;
    info.header.biHeight = -32;
    info.header.biPlanes = 1;
    info.header.biBitCount = 32;
    info.header.biCompression = bitfields ? BI_BITFIELDS : BI_RGB;
    /* The bitfield case puts the unused byte at the bottom, not the top. */
    info.masks[0] = 0xff000000;
    info.masks[1] = 0x00ff0000;
    info.masks[2] = 0x0000ff00;
    bitmap = CreateDIBSection(dc, (BITMAPINFO *)&info, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    if (!dc || !bitmap || !brush) { puts("FLOOD setup failed"); failures++; return; }
    old_bitmap = SelectObject(dc, bitmap);
    old_brush = SelectObject(dc, brush);
    for (y = 0; y < 32; y++)
        for (x = 0; x < 32; x++)
            bits[y * 32 + x] = bitfields
                ? (y == 16 ? alpha : 0x00ffff00 | alpha)
                : (y == 16 ? alpha << 24 : 0x0000ffff | alpha << 24);
    filled = ExtFloodFill(dc, 2, 30, type == FLOODFILLBORDER ? RGB(0,0,0) : RGB(0,255,255), type);
    sky = GetPixel(dc, 2, 2);
    ground = GetPixel(dc, 2, 30);
    checks++;
    if (!filled || sky != RGB(0,255,255) || ground != RGB(0,128,0)) failures++;
    printf("FLOOD alpha=%02x type=%u bitfields=%d filled=%d sky=%06lx ground=%06lx\n",
           alpha, type, bitfields, filled, (unsigned long)sky, (unsigned long)ground);
    SelectObject(dc, old_brush);
    SelectObject(dc, old_bitmap);
    DeleteObject(brush);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

int main(void)
{
    unsigned int alpha[] = {0, 0x7f, 0xff}, i, type, bitfields;
    for (bitfields = 0; bitfields < 2; bitfields++)
        for (type = FLOODFILLBORDER; type <= FLOODFILLSURFACE; type++)
            for (i = 0; i < sizeof(alpha) / sizeof(alpha[0]); i++)
                check_fill(alpha[i], type, bitfields);
    printf("FLOOD_RESULT checks=%u failures=%u\n", checks, failures);
    return failures ? 1 : 0;
}
