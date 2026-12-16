/* Repeated failed opens must not leave a stream in winmm's ID lookup tree.
 * Build with i686-w64-mingw32-gcc -O2 midi-stream-open.c -o midi.exe -lwinmm
 * Run in a fresh prefix with a timeout. Wine 11.0 can fault on the next open.
 */
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>

int main(void)
{
    void *buffers[64];
    unsigned int i;

    for (i = 0; i < 64; ++i)
    {
        UINT device = 0x7fff; /* Invalid output, independent of host MIDI devices. */
        HMIDISTRM stream = NULL;
        MMRESULT result = midiStreamOpen(&stream, &device, 1, 0, 0, CALLBACK_NULL);

        if (result == MMSYSERR_NOERROR)
        {
            midiStreamClose(stream);
            fprintf(stderr, "Unexpected success on open %u\n", i + 1);
            return 1;
        }
        if (result != MMSYSERR_BADDEVICEID && result != MMSYSERR_NODRIVER)
        {
            fprintf(stderr, "Unexpected result %u on open %u\n", result, i + 1);
            return 1;
        }
        /* Give the allocator a chance to reuse freed Win32 stream storage
         * between calls, as happens when the game loads another MIDI track. */
        buffers[i] = HeapAlloc(GetProcessHeap(), 0, 104);
        if (!buffers[i]) return 1;
        memset(buffers[i], 0xcc, 104);
    }
    for (i = 0; i < 64; ++i) HeapFree(GetProcessHeap(), 0, buffers[i]);
    puts("PASS-64-MIDI-OPENS");
    return 0;
}
