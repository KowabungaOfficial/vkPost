// Loaded into a program with LD_PRELOAD: lets one of vkPost's requests for memory fail, as in a 32-bit game that has used up its
// addresses. VKPOST_TEST_NO_MEMORY=<n>: the first request of the n-th place in vkPost's code that asks for memory (told apart by
// its callers). 0: none, and how many places there were is printed at the end. What a library does while it is being loaded
// doesn't count.
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

#include <dlfcn.h>
#include <execinfo.h>
#include <link.h>
#include <pthread.h>

namespace
{
    struct Range
    {
        uintptr_t first = 0, end = 0;
        bool      has(uintptr_t address) const
        {
            return address >= first && address < end;
        }
    };
    Range vkPost[4], standardLibrary, loader;
    int   vkPosts = 0;

    std::atomic<bool> ready{false}, failed{false};
    long              wanted = -1, places = 0;
    pthread_mutex_t   mutex = PTHREAD_MUTEX_INITIALIZER;
    uint64_t          known[1 << 16];
    thread_local bool inside = false;

    int lookAt(dl_phdr_info* library, size_t, void*)
    {
        const char* slash = std::strrchr(library->dlpi_name, '/');
        const char* name  = slash ? slash + 1 : library->dlpi_name;
        Range       range = {~uintptr_t(0), 0};
        for (int i = 0; i < library->dlpi_phnum; i++)
        {
            if (library->dlpi_phdr[i].p_type != PT_LOAD)
                continue;
            const uintptr_t first = library->dlpi_addr + library->dlpi_phdr[i].p_vaddr;
            range.first           = first < range.first ? first : range.first;
            range.end             = first + library->dlpi_phdr[i].p_memsz > range.end ? first + library->dlpi_phdr[i].p_memsz : range.end;
        }
        if ((!std::strcmp(name, "libvkpost.so") || !std::strcmp(name, "libvkpost-gl.so")) && vkPosts < 4)
            vkPost[vkPosts++] = range;
        else if (!std::strncmp(name, "libstdc++", 9))
            standardLibrary = range;
        else if (!std::strncmp(name, "ld-linux", 8))
            loader = range;
        return 0;
    }

    bool inVkPost(uintptr_t address)
    {
        for (int i = 0; i < vkPosts; i++)
            if (vkPost[i].has(address))
                return true;
        return false;
    }

    bool fails(void* caller)
    {
        if (!ready || inside || failed.load(std::memory_order_relaxed))
            return false;
        struct Inside
        {
            Inside() { inside = true; }
            ~Inside() { inside = false; }
        } now;
        static std::atomic<unsigned> calls{0};
        if (!vkPosts && calls++ % 64 == 0) // (the Vulkan layer comes later)
            dl_iterate_phdr(lookAt, nullptr);
        if (!vkPosts || !(inVkPost(uintptr_t(caller)) || standardLibrary.has(uintptr_t(caller))))
            return false;

        void*     frames[24];
        const int count = backtrace(frames, 24);
        uint64_t  hash  = 14695981039346656037ull;
        int       mine  = 0;
        for (int i = 1; i < count; i++)
        {
            const uintptr_t address = uintptr_t(frames[i]);
            if (loader.has(address))
                return false;
            if (inVkPost(address) && mine < 3)
                hash = (hash ^ address) * 1099511628211ull, mine++;
            else if (!mine && i > 2 && !standardLibrary.has(address))
                return false;
        }
        if (!mine)
            return false;
        pthread_mutex_lock(&mutex);
        size_t at = hash >> 48;
        while (known[at] && known[at] != hash)
            at = (at + 1) % (sizeof(known) / sizeof(known[0]));
        const long place = known[at] ? 0 : ++places;
        known[at]        = hash;
        pthread_mutex_unlock(&mutex);
        if (!place || place != wanted)
            return false;
        failed = true;
        std::fprintf(stderr, "no memory in place %ld:", place);
        for (int i = 1; i < count; i++)
        {
            Dl_info info;
            if (inVkPost(uintptr_t(frames[i])) && dladdr(frames[i], &info))
                std::fprintf(stderr, " %s+0x%zx", std::strrchr(info.dli_fname, '/') + 1, size_t(uintptr_t(frames[i]) - uintptr_t(info.dli_fbase)));
        }
        std::fprintf(stderr, "\n");
        return true;
    }

    void* give(size_t size, void* caller)
    {
        void* memory = fails(caller) ? nullptr : std::malloc(size ? size : 1);
        if (!memory)
            throw std::bad_alloc();
        return memory;
    }

    __attribute__((constructor)) void start()
    {
        const char* value = std::getenv("VKPOST_TEST_NO_MEMORY");
        wanted            = value ? std::atol(value) : -1;
        void* frame;
        backtrace(&frame, 1); // (loads what it needs)
        ready = wanted >= 0;
    }
    __attribute__((destructor)) void end()
    {
        if (wanted == 0)
            std::fprintf(stderr, "places that ask for memory: %ld\n", places);
    }
} // namespace

void* operator new(size_t size)
{
    return give(size, __builtin_return_address(0));
}
void* operator new[](size_t size)
{
    return give(size, __builtin_return_address(0));
}
void* operator new(size_t size, const std::nothrow_t&) noexcept
{
    return fails(__builtin_return_address(0)) ? nullptr : std::malloc(size ? size : 1);
}
void operator delete(void* memory) noexcept
{
    std::free(memory);
}
void operator delete[](void* memory) noexcept
{
    std::free(memory);
}
void operator delete(void* memory, size_t) noexcept
{
    std::free(memory);
}
void operator delete[](void* memory, size_t) noexcept
{
    std::free(memory);
}
