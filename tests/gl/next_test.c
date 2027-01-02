// A library that is preloaded after vkPost's and hooks a function that vkPost has no hook for: dlsym(RTLD_NEXT, ...) has to give
// it the one behind it, not its own again. (With a count: the mistake would end in an endless loop. And a function that nobody calls
// while the program starts: the sanitizers need most of them before they are ready)
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int getdtablesize(void);

static int calls;

__attribute__((visibility("default"))) int getdtablesize(void)
{
    int (*next)(void) = (int (*)(void)) dlsym(RTLD_NEXT, "getdtablesize");
    if (++calls > 1 || !next)
    {
        fprintf(stderr, "next test: %s\n", next ? "its own function again" : "no function");
        _exit(3);
    }
    const int size = next();
    calls          = 0;
    return size;
}

__attribute__((constructor)) static void test(void)
{
    if (getenv("NEXT_TEST"))
    {
        const int size = getdtablesize();
        // (only here: there's none behind it)
        void* const none = dlsym(RTLD_NEXT, "vkpostNextTestOnlyHere");
        fprintf(stderr, "next test: %s\n", size == (int) sysconf(_SC_OPEN_MAX) && !none ? "ok" : "wrong");
    }
}

__attribute__((visibility("default"))) void vkpostNextTestOnlyHere(void)
{
}
