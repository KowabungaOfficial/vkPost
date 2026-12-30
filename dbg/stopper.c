// stops the whole program at the crash, so that a debugger can look at it
#define _GNU_SOURCE
#include <signal.h>
#include <string.h>
#include <unistd.h>
#include <sys/syscall.h>
static void crashed(int s, siginfo_t* i, void* c) { (void) i; (void) c; (void) s; kill(getpid(), SIGSTOP); for (;;) pause(); }
__attribute__((constructor)) static void start(void)
{
    static char stack[65536];
    stack_t st = {.ss_sp = stack, .ss_size = sizeof(stack)};
    sigaltstack(&st, 0);
    struct sigaction a;
    memset(&a, 0, sizeof(a));
    a.sa_sigaction = crashed;
    a.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &a, 0); sigaction(SIGABRT, &a, 0); sigaction(SIGBUS, &a, 0); sigaction(SIGFPE, &a, 0); sigaction(SIGILL, &a, 0);
}
