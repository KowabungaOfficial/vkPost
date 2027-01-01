// Loaded into a program with LD_PRELOAD: a controller (an Xbox one, as the xpad driver shows it) for a test, on computers
// without one. Its events are those written into the pipe VKPOST_TEST_CONTROLLER names, as struct input_event.
#define _GNU_SOURCE
// (open and open64 are two functions here)
#undef _FILE_OFFSET_BITS
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

static int controller = -1;

// the folder of the input devices has one: it's listed from the folder the pipe is in, event0
static const char* redirected(const char* path, char* buffer, size_t size)
{
    const char* pipe = getenv("VKPOST_TEST_CONTROLLER"); // <folder>/event0
    if (!pipe || strncmp(path, "/dev/input", 10) != 0)
        return path;
    if (path[10] == '/')
        return pipe;
    snprintf(buffer, size, "%.*s", (int) (strrchr(pipe, '/') - pipe), pipe);
    return buffer;
}

// opens what an open() of a program asks for, with the C library's function of that name
static int openWith(const char* name, int folder, const char* path, int flags, mode_t mode)
{
    void*       real = dlsym(RTLD_NEXT, name);
    char        buffer[4096];
    const char* to = redirected(path, buffer, sizeof(buffer));
    // (read and write: a pipe that nobody writes to yet isn't at its end)
    if (to != path && to != buffer)
        flags = O_RDWR | O_NONBLOCK | O_CLOEXEC;
    int (*openFile)(const char*, int, ...);
    int (*openAt)(int, const char*, int, ...);
    *(void**) &openFile = real;
    *(void**) &openAt   = real;
    const int fd = strncmp(name, "openat", 6) == 0 ? openAt(folder, to, flags, mode) : openFile(to, flags, mode);
    if (to != path && to != buffer)
        controller = fd;
    return fd;
}

#define MODE(flags) \
    va_list list; \
    va_start(list, flags); \
    const mode_t mode = (flags & (O_CREAT | O_TMPFILE)) ? va_arg(list, mode_t) : 0; \
    va_end(list)

__attribute__((visibility("default"))) int open(const char* path, int flags, ...)
{
    MODE(flags);
    return openWith("open", -1, path, flags, mode);
}

__attribute__((visibility("default"))) int open64(const char* path, int flags, ...)
{
    MODE(flags);
    return openWith("open64", -1, path, flags, mode);
}

__attribute__((visibility("default"))) int openat(int folder, const char* path, int flags, ...)
{
    MODE(flags);
    return openWith("openat", folder, path, flags, mode);
}

__attribute__((visibility("default"))) int openat64(int folder, const char* path, int flags, ...)
{
    MODE(flags);
    return openWith("openat64", folder, path, flags, mode);
}

// (what openat() is in the C++ library, which lists folders with it)
__attribute__((visibility("default"))) int __openat_2(int folder, const char* path, int flags)
{
    return openWith("openat", folder, path, flags, 0);
}

__attribute__((visibility("default"))) DIR* opendir(const char* path)
{
    DIR* (*real)(const char*);
    *(void**) &real = dlsym(RTLD_NEXT, "opendir");
    char buffer[4096];
    return real(redirected(path, buffer, sizeof(buffer)));
}

__attribute__((visibility("default"))) int ioctl(int fd, unsigned long request, ...)
{
    int (*real)(int, unsigned long, ...);
    *(void**) &real = dlsym(RTLD_NEXT, "ioctl");
    va_list list;
    va_start(list, request);
    void* argument = va_arg(list, void*);
    va_end(list);
    if (fd < 0 || fd != controller || _IOC_TYPE(request) != 'E')
        return real(fd, request, argument);
    const size_t   size  = _IOC_SIZE(request);
    unsigned char* bytes = argument;
    if (_IOC_NR(request) == _IOC_NR(EVIOCGBIT(EV_KEY, 0)))
    {
        static const int buttons[] = {BTN_A, BTN_B, BTN_X, BTN_Y, BTN_TL, BTN_TR, BTN_SELECT, BTN_START, BTN_MODE, BTN_THUMBL, BTN_THUMBR};
        memset(bytes, 0, size);
        for (size_t i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++)
            if ((size_t) buttons[i] / 8 < size)
                bytes[buttons[i] / 8] |= (unsigned char) (1 << (buttons[i] % 8));
        return 0;
    }
    if (_IOC_NR(request) == _IOC_NR(EVIOCGNAME(0)))
    {
        snprintf(argument, size, "Test controller");
        return 0;
    }
    if (_IOC_NR(request) == _IOC_NR(EVIOCGRAB))
        return 0;
    if (_IOC_DIR(request) == _IOC_READ) // EVIOCGKEY, EVIOCGABS: nothing is held, the sticks are in the middle
    {
        memset(bytes, 0, size);
        if (_IOC_NR(request) >= 0x40)
            ((struct input_absinfo*) argument)->maximum = 255, ((struct input_absinfo*) argument)->value = 128;
        if (_IOC_NR(request) == 0x40 + ABS_Z || _IOC_NR(request) == 0x40 + ABS_RZ)
            ((struct input_absinfo*) argument)->value = 0;
        return 0;
    }
    errno = EINVAL;
    return -1;
}
