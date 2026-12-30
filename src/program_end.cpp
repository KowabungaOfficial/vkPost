#include "program_end.hpp"

// vkPost's global objects aren't destroyed when the program ends.
//
// Games call exit() while another thread is still drawing, and some destroy their Vulkan device only in the destructor of
// a global object, which runs after the ones of a library that was loaded later. Both ended in vkPost with its tables gone,
// and the game crashed when it was quit.
//
// The compiler registers the destructor of every global object with __cxa_atexit(). This one is only for this library
// (hidden: nothing else sees it) and does nothing. The memory goes with the process. What has to be done is in
// finishAtEnd().
extern "C" __attribute__((visibility("hidden"))) int __cxa_atexit(void (*)(void*), void*, void*) noexcept
{
    return 0;
}

namespace
{
    __attribute__((destructor)) void atEnd()
    {
        vkPost::finishAtEnd();
    }
} // namespace
