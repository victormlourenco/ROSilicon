// The hot-pages patch: code and the data it writes in one page.
//
//   test_jit_hot_page CALLS [fast]
//
// Rewrites a function 200 times and calls it each time, which has to keep
// working: the page is not hot then, since each write reaches translated code.
// Then calls a function that counts in its own page CALLS times. With `fast`
// that has to take under 1 us a call, which stock Rosetta is nowhere near.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>

void rosetta_init_hot_pages(void);

int main(int argc, char** argv) {
    rosetta_init_hot_pages();
    const long calls = argc > 1 ? atol(argv[1]) : 100000;
    const int fast = argc > 2 && strcmp(argv[2], "fast") == 0;
    unsigned char* page =
        mmap(NULL, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (page == MAP_FAILED) {
        perror("mmap");
        return 1;
    }

    int missed = 0;
    unsigned char ret_imm[] = {0xB8, 0, 0, 0, 0, 0xC3};  // mov eax, imm32; ret
    for (int i = 1; i <= 200; ++i) {
        memcpy(ret_imm + 1, &i, 4);
        memcpy(page + 0x100, ret_imm, sizeof(ret_imm));
        missed += ((int (*)(void))(page + 0x100))() != i;
    }

    volatile unsigned* counter = (volatile unsigned*)(page + 0x800);
    const unsigned char count[] = {0x83, 0x05, 0xF9, 0x07, 0x00, 0x00, 0x01,  // add [rip+0x7f9], 1
                                   0xC3};
    memcpy(page, count, sizeof(count));
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    for (long i = 0; i < calls; ++i) {
        ((void (*)(void))page)();
    }
    clock_gettime(CLOCK_MONOTONIC, &b);
    const double us = ((b.tv_sec - a.tv_sec) * 1e6 + (b.tv_nsec - a.tv_nsec) / 1e3) / (double)calls;
    const int ok = missed == 0 && *counter == (unsigned)calls && (!fast || us < 1);
    printf("%s: %d of 200 rewrites missed, counted %u of %ld, %.3f us/call\n", ok ? "PASS" : "FAIL",
           missed, *counter, calls, us);
    return !ok;
}
