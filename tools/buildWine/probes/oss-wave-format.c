/* Build: i686-w64-mingw32-gcc -O2 oss-wave-format.c -o oss-probe.exe -lwinmm
 * Run in the web player at its default 11025 Hz and again at audioFreq=22050.
 * Spherejongg plays unsigned 8-bit mono WAVs via PlaySound. Direct opens must
 * agree with format queries so WinMM knows when it needs to convert the PCM.
 */
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>

static MMRESULT try_open(const WAVEFORMATEX *fmt, DWORD flags)
{
    HWAVEOUT out = NULL;
    MMRESULT result = waveOutOpen(&out, WAVE_MAPPER, fmt, 0, 0, flags);
    if (result == MMSYSERR_NOERROR && !(flags & WAVE_FORMAT_QUERY))
        result = waveOutClose(out);
    return result;
}

int main(void)
{
    const DWORD rates[] = {11025, 22050, 44100};
    unsigned int i, failures = 0;

    for (i = 0; i < sizeof(rates) / sizeof(rates[0]); ++i)
    {
        WAVEFORMATEX fmt = {WAVE_FORMAT_PCM, 1, rates[i], rates[i], 1, 8, 0};
        MMRESULT query = try_open(&fmt, WAVE_FORMAT_QUERY | WAVE_FORMAT_DIRECT);
        MMRESULT direct = try_open(&fmt, WAVE_FORMAT_DIRECT);
        MMRESULT mapped = try_open(&fmt, 0);

        printf("OSS_WAVE rate=%lu query=%u direct=%u mapped=%u\n",
               rates[i], query, direct, mapped);
        if ((query != MMSYSERR_NOERROR && query != WAVERR_BADFORMAT) ||
            direct != query || mapped != MMSYSERR_NOERROR)
            ++failures;
    }
    printf("OSS_WAVE_RESULT %s\n", failures ? "FAIL" : "PASS");
    return failures != 0;
}
