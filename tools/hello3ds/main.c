/* Phase 0 smoke test: proves devkitARM + libctru + 3dslink reach the console
 * and that the SD-card log (platform/3ds/log.c) works. The log header
 * records the numbers the port depends on: model and available memory. */
#include <3ds.h>
#include <stdio.h>

#include "log.h"

int main(void)
{
    gfxInitDefault();
    consoleInit(GFX_TOP, NULL);

    log_open("ink-ribbon hello", true);
    printf("\nPress A to write a test line, START to exit.\n");

    unsigned presses = 0;
    while (aptMainLoop()) {
        hidScanInput();
        u32 down = hidKeysDown();
        if (down & KEY_START)
            break;
        if (down & KEY_A)
            log_line("A pressed (%u)", ++presses);
        gfxFlushBuffers();
        gfxSwapBuffers();
        gspWaitForVBlank();
    }

    log_close();
    gfxExit();
    return 0;
}
