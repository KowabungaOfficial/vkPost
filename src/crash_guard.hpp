#pragma once

#include <csetjmp>
#include <cstddef>
#include <cstdint>
#include <string>

namespace vkPost
{
    class Config;

    // What a crash in vkPost's own work turns into: an error like any other (guarded.hpp's contained()), so that vkPost
    // turns itself off and the game goes on.
    //
    // While a CrashSection exists its thread is watched: SIGSEGV, SIGBUS, SIGFPE, SIGILL and SIGABRT in it jump back to
    // where the section began (sigsetjmp of environment), without unwinding: locks and memory of the code that crashed stay
    // as they are, vkPost must not go on using them. The signals of every other thread, and what Wine's or the game's own
    // handler has to see (a page they protect), go on to the handler that was there before. The handlers are only installed
    // as long as there is a section, a few microseconds for each, and run on a stack of their own: using up the thread's stack is
    // a crash like the others.
    //
    // What it can't help with: a crash elsewhere (in the game, in Wine, in a thread of the driver), and one that leaves the
    // driver holding a lock.
    class CrashSection
    {
    public:
        CrashSection();
        ~CrashSection();
        CrashSection(const CrashSection&)            = delete;
        CrashSection& operator=(const CrashSection&) = delete;

        // false: turned off, or a build that can't (the sanitizers have their own handlers)
        bool armed() const
        {
            return slot != nullptr;
        }
        // after the jump: ends the section and says what happened, in a line
        std::string crashed();

        sigjmp_buf environment;

        struct Slot;

    private:
        friend struct CrashHandler;

        void leave();

        Slot*         slot  = nullptr;
        CrashSection* outer = nullptr;

        // filled in by the signal handler
        int       signal = 0;
        void*     address = nullptr;
        uintptr_t code    = 0;   // where it crashed
        uintptr_t stack[256];    // the top of the stack, the callers' addresses are in it
        size_t    stackWords = 0;
        bool      stackUsedUp = false;
    };

    // whether a crash was caught in this process: what the code that crashed was working on is left alone from then on
    bool crashHappened();

    // With the config read: crashGuard = off turns the sections off (VKPOST_CRASH_GUARD=0 does from the start), and the
    // name of the game for the crash log
    void setUpCrashGuard(Config* config);

    // what vkPost is doing, for the crash log ("setting up the effect smaa"); cheap
    void crashStep(const std::string& what);

    // Writes <cache>/vkPost/crash/<game>.log: where vkPost failed and why, the system, vkPost's messages so far. Returns its
    // path, "" if it couldn't be written.
    std::string writeCrashLog(const std::string& where, const std::string& why);
} // namespace vkPost
