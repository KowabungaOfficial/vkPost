// siglongjmp from a signal stack to the thread's own: _FORTIFY_SOURCE's check of the stack pointers isn't for that
#undef _FORTIFY_SOURCE
#define _FORTIFY_SOURCE 0

#include "crash_guard.hpp"

#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <mutex>

#include <dlfcn.h>
#include <pthread.h>
#include <sys/auxv.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <ucontext.h>
#include <unistd.h>

#include "config.hpp"
#include "config_paths.hpp"
#include "disk_cache.hpp"
#include "logger.hpp"

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define VKPOST_CRASH_SECTIONS 0
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define VKPOST_CRASH_SECTIONS 0
#endif
#endif
#ifndef VKPOST_CRASH_SECTIONS
#define VKPOST_CRASH_SECTIONS 1
#endif

namespace vkPost
{
    struct CrashSection::Slot
    {
        uintptr_t     thread;   // its thread pointer, 0: free
        int           kernelId; // its ID for the kernel
        CrashSection* section;
        // The handler's own stack, for a thread that has none for its signals: when a crash is a stack that is used up, there's
        // no room for the handler on it, and the kernel would end the program. Kept for the slot's next thread.
        void*   signalStack;
        bool    installed; // and the thread uses it now
        stack_t before;    // the thread's own, if it has one

        static constexpr size_t signalStackSize = 128 * 1024; // (the handler of the game can run on it, too)
    };

    namespace
    {
        constexpr int signals[]   = {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT};
        constexpr int signalCount = sizeof(signals) / sizeof(signals[0]);

        CrashSection::Slot slots[64];
        struct sigaction   previous[signalCount]; // the handlers of Wine or the game
        std::mutex         installMutex;
        int                sections = 0; // with installMutex

        std::atomic<bool> happened{false};
        std::atomic<bool> enabled{[] {
            const char* variable = std::getenv("VKPOST_CRASH_GUARD");
            return !(variable && variable[0] == '0');
        }()};

        char step[128] = "";

        std::mutex  logMutex;
        std::string game;        // for the log's name
        std::string lastDetails; // the code addresses of the last crash, for the log

        // Whose signal is it? The handler can run in a thread that is executing Windows code. There it must not use the C
        // library's thread data (errno, thread_local, the stack protector's canary): the segment registers can point
        // elsewhere. And no system calls: Wine takes every one that a thread makes there for a Windows one (syscall user
        // dispatch) and the thread runs wild. So a thread is recognized by its thread pointer, from the register.
        // Its value identifies the thread as long as it exists.
        __attribute__((always_inline)) inline uintptr_t threadPointer()
        {
            uintptr_t pointer = 0;
#if defined(__x86_64__)
            __asm__("movq %%fs:0, %0" : "=r"(pointer)); // the first word of the thread data is its address
#elif defined(__i386__)
            __asm__("movl %%gs:0, %0" : "=r"(pointer));
#elif defined(__aarch64__)
            __asm__("mrs %0, tpidr_el0" : "=r"(pointer));
#else
            pointer = uintptr_t(pthread_self());
#endif
            return pointer;
        }

#if defined(__x86_64__)
        // rdfsbase may be used (Linux 5.9 and an Ivy Bridge or newer), HWCAP2_FSGSBASE
        const bool canReadBase = getauxval(AT_HWCAP2) & 2;
#endif

        // whether the interrupted thread, with its stack at stack, is the one of the section
        __attribute__((always_inline)) inline bool isThread(uintptr_t pointer, int kernelId, const void* section, uintptr_t stack)
        {
#if defined(__x86_64__)
            if (canReadBase)
            {
                uintptr_t base;
                __asm__("rdfsbase %0" : "=r"(base));
                return base == pointer;
            }
#elif defined(__aarch64__)
            return threadPointer() == pointer;
#endif
            // Else by asking the kernel, which is only allowed for a thread that isn't running Windows code: those have
            // another stack, this one's is right below the section
            const uintptr_t top = uintptr_t(section);
            if (stack > top || top - stack > 512 * 1024)
                return false;
            int id = 0;
#if defined(__x86_64__)
            long result;
            __asm__ volatile("syscall" : "=a"(result) : "a"(SYS_gettid) : "rcx", "r11", "memory");
            id = int(result);
#elif defined(__i386__)
            __asm__ volatile("int $0x80" : "=a"(id) : "a"(SYS_gettid) : "memory"); // not the vDSO, it is found with %gs
#else
            id = int(syscall(SYS_gettid));
#endif
            return id == kernelId;
        }

        const char* signalName(int number)
        {
            switch (number)
            {
                case SIGSEGV: return "SIGSEGV";
                case SIGBUS: return "SIGBUS";
                case SIGFPE: return "SIGFPE";
                case SIGILL: return "SIGILL";
                case SIGABRT: return "SIGABRT";
                default: return "a signal";
            }
        }

        std::string hex(uintptr_t value)
        {
            char text[32];
            std::snprintf(text, sizeof(text), "0x%zx", size_t(value));
            return text;
        }

        // "libvulkan_lvp.so+0x1234", "" if the address isn't in a library or program
        std::string codeName(uintptr_t address)
        {
            Dl_info info;
            if (!address || !dladdr(reinterpret_cast<void*>(address), &info) || !info.dli_fname)
                return {};
            const std::string file = info.dli_fname;
            std::string       name = file.substr(file.rfind('/') + 1) + "+" + hex(address - reinterpret_cast<uintptr_t>(info.dli_fbase));
            if (info.dli_sname)
                name += " (" + std::string(info.dli_sname) + ")";
            return name;
        }
    } // namespace

    struct CrashHandler
    {
        // what the thread was doing when the signal came
        __attribute__((always_inline)) static inline void registers(const void* context, uintptr_t& code, uintptr_t& stack)
        {
            const auto& machine = static_cast<const ucontext_t*>(context)->uc_mcontext;
#if defined(__x86_64__)
            code  = uintptr_t(machine.gregs[REG_RIP]);
            stack = uintptr_t(machine.gregs[REG_RSP]);
#elif defined(__i386__)
            code  = uintptr_t(machine.gregs[REG_EIP]);
            stack = uintptr_t(machine.gregs[REG_ESP]);
#elif defined(__aarch64__)
            code  = uintptr_t(machine.pc);
            stack = uintptr_t(machine.sp);
#else
            (void) machine;
            code = stack = 0;
#endif
        }

        [[noreturn]] static void recover(CrashSection* section, int number, const siginfo_t* info, const void* context)
        {
            section->signal  = number;
            section->address = number == SIGABRT ? nullptr : info->si_addr;
            uintptr_t top    = 0;
            registers(context, section->code, top);
            // the stack may be what's broken: the kernel copies it
            section->stackUsedUp = number == SIGSEGV && atStackPointer(info, top);
            iovec   to   = {section->stack, sizeof(section->stack)};
            iovec   from = {reinterpret_cast<void*>(top & ~(sizeof(uintptr_t) - 1)), sizeof(section->stack)};
            ssize_t read = process_vm_readv(getpid(), &to, 1, &from, 1, 0);
            for (int page = 0; section->stackUsedUp && read <= 0 && page < 16; page++)
            {
                // (it points behind the end: what is there begins a page or a few further up)
                from.iov_base = reinterpret_cast<void*>((uintptr_t(from.iov_base) | 4095) + 1);
                read          = process_vm_readv(getpid(), &to, 1, &from, 1, 0);
            }
            section->stackWords = read > 0 ? size_t(read) / sizeof(uintptr_t) : 0;
            siglongjmp(section->environment, 1);
        }

        // the thread runs into the end of its stack
        static bool atStackPointer(const siginfo_t* info, uintptr_t stack)
        {
            const uintptr_t address = uintptr_t(info->si_addr);
            return address + 4096 >= stack && address < stack + 64 * 1024;
        }

        // no thread data and no system calls before the thread is known to be ours, see threadPointer()
        __attribute__((no_stack_protector)) static void handle(int number, siginfo_t* info, void* context)
        {
            int index = 0;
            while (index < signalCount - 1 && signals[index] != number)
                index++;
            const struct sigaction& before     = previous[index];
            const bool              hasHandler = (before.sa_flags & SA_SIGINFO) || (before.sa_handler != SIG_DFL && before.sa_handler != SIG_IGN);

            // Sent from outside (kill): not a crash. A page that is there but protected: with a handler of Wine or a
            // garbage collector that is how they work, they make the page usable and go on.
            const bool sent       = info->si_code == SI_USER;
            // (The protected page behind the end of a stack isn't one of those.)
            uintptr_t code, stack;
            registers(context, code, stack);
            const bool theirsToFix = number == SIGSEGV && info->si_code == SEGV_ACCERR && hasHandler && !atStackPointer(info, stack);
            if (!sent && !theirsToFix)
            {
                const uintptr_t here = uintptr_t(__builtin_frame_address(0));
                for (CrashSection::Slot& slot : slots)
                {
                    CrashSection* section = __atomic_load_n(&slot.section, __ATOMIC_ACQUIRE);
                    if (!section)
                        continue;
                    // on the stack that this slot's thread got, it's that one; the others have to be looked at
                    const uintptr_t own = uintptr_t(slot.signalStack);
                    if ((slot.installed && here > own && here <= own + CrashSection::Slot::signalStackSize) || isThread(slot.thread, slot.kernelId, section, stack))
                        recover(section, number, info, context);
                }
            }

            // not ours: as if vkPost weren't there
            if (before.sa_flags & SA_SIGINFO)
                before.sa_sigaction(number, info, context);
            else if (hasHandler)
                before.sa_handler(number);
            else
            {
                // the default action, when the instruction runs again; a signal that was sent is sent again
                struct sigaction standard = {};
                standard.sa_handler       = SIG_DFL;
                sigaction(number, &standard, nullptr);
                if (info->si_code <= 0)
                    raise(number);
            }
        }
    };

    CrashSection::CrashSection()
    {
        if (!VKPOST_CRASH_SECTIONS || !enabled.load(std::memory_order_relaxed))
            return;
        const uintptr_t me   = threadPointer();
        Slot*           free = nullptr;
        for (Slot& candidate : slots)
        {
            const uintptr_t thread = __atomic_load_n(&candidate.thread, __ATOMIC_RELAXED);
            if (thread == me)
            {
                // a section inside of one: this one gets the thread's crashes until it ends
                slot  = &candidate;
                outer = candidate.section;
                __atomic_store_n(&candidate.section, this, __ATOMIC_RELEASE);
                return;
            }
            if (!thread && !free)
                free = &candidate;
        }
        for (Slot* candidate = free; candidate && candidate < slots + sizeof(slots) / sizeof(slots[0]); candidate++)
        {
            uintptr_t none = 0;
            if (__atomic_compare_exchange_n(&candidate->thread, &none, me, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
            {
                slot           = candidate;
                slot->kernelId = int(syscall(SYS_gettid));
                break;
            }
        }
        if (!slot)
            return; // more threads at once than slots
        slot->installed = false;
        if (sigaltstack(nullptr, &slot->before) != 0)
            slot->before.ss_flags = SS_ONSTACK; // (not touched)
        else if (slot->before.ss_flags & SS_DISABLE)
        {
            if (!slot->signalStack)
            {
                void* memory = mmap(nullptr, Slot::signalStackSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_STACK, -1, 0);
                slot->signalStack = memory == MAP_FAILED ? nullptr : memory;
            }
            stack_t mine    = {};
            mine.ss_sp      = slot->signalStack;
            mine.ss_size    = Slot::signalStackSize;
            slot->installed = slot->signalStack && sigaltstack(&mine, nullptr) == 0;
        }

        {
            std::lock_guard<std::mutex> lock(installMutex);
            if (sections++ == 0)
            {
                for (int i = 0; i < signalCount; i++)
                {
                    struct sigaction now;
                    if (sigaction(signals[i], nullptr, &now) != 0)
                        continue;
                    // ours is still there: whoever replaced it between two sections put it back
                    if ((now.sa_flags & SA_SIGINFO) && now.sa_sigaction == CrashHandler::handle)
                        continue;
                    previous[i]              = now;
                    struct sigaction mine    = {};
                    mine.sa_sigaction        = CrashHandler::handle;
                    mine.sa_mask             = now.sa_mask;
                    mine.sa_flags            = SA_SIGINFO | SA_ONSTACK | (now.sa_flags & (SA_RESTART | SA_NODEFER));
                    sigaction(signals[i], &mine, nullptr);
                }
            }
        }
        __atomic_store_n(&slot->section, this, __ATOMIC_RELEASE);
    }

    void CrashSection::leave()
    {
        if (!slot)
            return;
        __atomic_store_n(&slot->section, outer, __ATOMIC_RELEASE);
        if (!outer)
        {
            // the thread has no signal stack again
            stack_t now;
            if (slot->installed && sigaltstack(nullptr, &now) == 0 && now.ss_sp == slot->signalStack)
            {
                stack_t none  = {};
                none.ss_flags = SS_DISABLE;
                sigaltstack(&none, nullptr);
            }
            slot->installed = false;
            __atomic_store_n(&slot->thread, uintptr_t(0), __ATOMIC_RELEASE);
            std::lock_guard<std::mutex> lock(installMutex);
            if (--sections == 0)
            {
                for (int i = 0; i < signalCount; i++)
                {
                    // unless somebody else took over meanwhile
                    struct sigaction now;
                    if (sigaction(signals[i], nullptr, &now) == 0 && (now.sa_flags & SA_SIGINFO) && now.sa_sigaction == CrashHandler::handle)
                        sigaction(signals[i], &previous[i], nullptr);
                }
            }
        }
        slot = nullptr;
    }

    CrashSection::~CrashSection()
    {
        leave();
    }

    std::string CrashSection::crashed()
    {
        // With SS_AUTODISARM a signal stack is gone while a handler runs, and back when it returns. vkPost's didn't return
        if (slot && !slot->installed && !(slot->before.ss_flags & (SS_ONSTACK | SS_DISABLE)))
            sigaltstack(&slot->before, nullptr);
        leave();
        happened = true;

        std::string what = std::string("it crashed: ") + signalName(signal);
        if (signal == SIGSEGV || signal == SIGBUS)
            what += " (memory at " + hex(reinterpret_cast<uintptr_t>(address)) + ")";
        const std::string where = codeName(code);
        what += " in " + (where.empty() ? "unknown code at " + hex(code) : where);
        if (stackUsedUp)
            what += ", the thread's stack is used up";

        // the addresses of code on the stack: the callers, and some left over from earlier calls
        std::string details = "Code on the stack (the callers, the latest first, with some leftovers):\n";
        int         lines   = 0;
        for (size_t i = 0; i < stackWords && lines < 24; i++)
        {
            const std::string name = codeName(stack[i]);
            if (name.empty() || stack[i] % 4096 < 64)
                continue;
            details += "  " + name + "\n";
            lines++;
        }
        std::lock_guard<std::mutex> lock(logMutex);
        lastDetails = lines ? details : "";
        return what;
    }

    bool crashHappened()
    {
        return happened;
    }

    void setUpCrashGuard(Config* config)
    {
        if (!config->getOption<bool>("crashGuard", true))
            enabled = false;
        std::lock_guard<std::mutex> lock(logMutex);
        game = config->getAppName();
    }

    void crashStep(const std::string& what)
    {
        const size_t length = std::min(what.size(), sizeof(step) - 1);
        std::memcpy(step, what.data(), length);
        step[length] = '\0';
    }

    std::string writeCrashLog(const std::string& where, const std::string& why)
    {
        std::lock_guard<std::mutex> lock(logMutex);
        const std::string           folder = cacheDirectory("crash");
        if (folder.empty())
            return {};
        std::string name = game.empty() ? "unknown" : game;
        std::replace(name.begin(), name.end(), '/', '_');
        const std::string path = folder + "/" + name + ".log";

        char         date[64] = "";
        const time_t now      = std::time(nullptr);
        struct tm    local;
        if (localtime_r(&now, &local))
            std::strftime(date, sizeof(date), "%Y-%m-%d %H:%M:%S", &local);

        std::ofstream file(path, std::ios::trunc);
        file << "vkPost crash log of " << name << ", " << date << "\n\n"
             << "vkPost " << VKPOST_VERSION << " (" << sizeof(void*) * 8 << "-bit) failed in " << where << ":\n"
             << why << "\n";
        if (step[0])
            file << "It was " << step << ".\n";
        file << "It turned itself off and the game went on without effects.\n\n"
             << "To report it: https://github.com/KowabungaOfficial/vkPost/issues, with this file\n\n";
        if (!lastDetails.empty())
            file << lastDetails << "\n";
        file << "System:";
        for (const char* variable : {"SteamAppId", "STEAM_COMPAT_TOOL_PATHS", "FLATPAK_ID", "XDG_CURRENT_DESKTOP", "XDG_SESSION_TYPE", "DISPLAY", "WAYLAND_DISPLAY",
                                     "GAMESCOPE_WAYLAND_DISPLAY", "WINE_GRAPHICS_DRIVER", "MANGOHUD", "ENABLE_VKPOST", "ENABLE_VKBASALT", "VK_INSTANCE_LAYERS"})
        {
            const char* value = std::getenv(variable);
            if (value && *value)
                file << " " << variable << "=" << std::string(value).substr(0, 200);
        }
        file << "\n\nvkPost's messages:\n" << Logger::remembered();
        file.close();
        return file ? path : std::string();
    }
} // namespace vkPost
