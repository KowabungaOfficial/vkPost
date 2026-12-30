// A native Wayland window drawn with Vulkan that prints the keys, clicks and movements it gets, for the settings menu's
// test in tests/run-runtime-tests.sh: which of them reach a program while vkPost's menu is open.
//
//   vkpost-wayland-input-test [--lock 1] [--dispatcher 1] [--hide 1] [--again SECONDS] [--late N] [--scale N] [--churn 1] [--exit SECONDS] [--global 1] [--seconds N]
//     --lock:       locks the mouse like a first-person game (its movements come as zwp_relative_pointer_v1)
//     --dispatcher: one function for all events of an object, as Rust's and C++'s Wayland libraries do, instead of a table
//     --hide:       hides the mouse's pointer
//     --churn:      reads its events in a thread of its own (as Wine does) and makes new objects there all the time
//     --exit:       another thread ends the program with exit() then, while this one goes on drawing
//     --global:     ends with return from main() and destroys its Vulkan objects only after that, as the destructor of a
//                   global object does
//     SIGUSR1:      it forks a child that ends with exit() at once, and goes on
//     SIGUSR2:      it destroys its Vulkan objects, reads its events for two more seconds, closes its window and its
//                   connection to the compositor, and starts again with new ones
//     --scale:      its image has that many pixels for a unit of the window, as on a screen with a scale
//     --late:       reads its events every N frames only, when vkPost has long seen them
//     --again:      after that many seconds, it destroys its keyboard and pointer and makes new ones
//
// Prints "key 103 down", "button 272 up", "motion 10 20", "relative 3 4", "wheel", "enter", "leave", and "cursor" when it
// sets its pointer image, which programs do with every enter.

#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <poll.h>
#include <pthread.h>

#include <wayland-client.h>
#define VK_USE_PLATFORM_WAYLAND_KHR
#include <vulkan/vulkan.h>

#include "pointer-constraints-unstable-v1-client-protocol.h"
#include "relative-pointer-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

// the program ends once: exit() in two threads at the same time isn't allowed (before glibc 2.41)
static int  ending;
static void endWith(int code)
{
    if (__atomic_exchange_n(&ending, 1, __ATOMIC_ACQ_REL))
        for (;;)
            pause();
    exit(code);
}

static volatile sig_atomic_t wantsChild, wantsRestart;
static void                  onSignal(int number)
{
    if (number == SIGUSR1)
        wantsChild = 1;
    else
        wantsRestart = 1;
}
static void makeChild(void)
{
    fflush(stdout);
    const pid_t child = fork();
    if (child == 0)
    {
        alarm(3); // (a driver may wait for its threads, which the child doesn't have)
        exit(0);
    }
    int status = -1;
    waitpid(child, &status, 0);
    printf("child ended: %d\n", status);
}

#define CHECK(call)                                                      \
    do                                                                   \
    {                                                                    \
        VkResult result_ = (call);                                       \
        if (result_ < 0)                                                 \
        {                                                                \
            printf("%s failed: %d\n", #call, (int) result_);             \
            endWith(1);                                                  \
        }                                                                \
    } while (0)

static struct wl_compositor*                   compositor;
static struct wl_seat*                         seat;
static struct xdg_wm_base*                     shell;
static struct zwp_pointer_constraints_v1*      constraints;
static struct zwp_relative_pointer_manager_v1* relativeManager;
static struct wl_surface*                      surface;
static struct wl_keyboard*                     keyboard;
static struct wl_pointer*                      pointer;
static struct zwp_relative_pointer_v1*         relative;
static struct zwp_locked_pointer_v1*           lock;
static int                                     useDispatcher, useLock, hideCursor, configured, closed;
static int                                     magic = 4711; // what the objects carry: it has to come back with each event

static void check(void* data)
{
    if (data != &magic)
    {
        printf("wrong data %p\n", data);
        exit(1);
    }
}

static void keyEvent(uint32_t key, uint32_t state)
{
    printf("key %u %s\n", key, state ? "down" : "up");
}
static void enterEvent(uint32_t serial, struct wl_surface* entered, double x, double y)
{
    if (entered != surface)
        printf("enter of another surface\n");
    printf("enter %.0f %.0f\n", x, y);
    if (hideCursor)
        wl_pointer_set_cursor(pointer, serial, NULL, 0, 0);
    printf("cursor\n");
}

static void onKeymap(void* data, struct wl_keyboard* k, uint32_t format, int32_t fd, uint32_t size)
{
    check(data);
    close(fd);
}
static void onKeyboardEnter(void* data, struct wl_keyboard* k, uint32_t serial, struct wl_surface* s, struct wl_array* keys) { check(data); }
static void onKeyboardLeave(void* data, struct wl_keyboard* k, uint32_t serial, struct wl_surface* s) { check(data); }
static void onKey(void* data, struct wl_keyboard* k, uint32_t serial, uint32_t t, uint32_t key, uint32_t state)
{
    check(data);
    if (k != keyboard)
        printf("wrong keyboard\n");
    keyEvent(key, state);
}
static void onModifiers(void* data, struct wl_keyboard* k, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e) { check(data); }
static void onRepeat(void* data, struct wl_keyboard* k, int32_t rate, int32_t delay) { check(data); }
static const struct wl_keyboard_listener keyboardListener = {onKeymap, onKeyboardEnter, onKeyboardLeave, onKey, onModifiers, onRepeat};

static void onEnter(void* data, struct wl_pointer* p, uint32_t serial, struct wl_surface* s, wl_fixed_t x, wl_fixed_t y)
{
    check(data);
    enterEvent(serial, s, wl_fixed_to_double(x), wl_fixed_to_double(y));
}
static void onLeave(void* data, struct wl_pointer* p, uint32_t serial, struct wl_surface* s)
{
    check(data);
    printf("leave\n");
}
static void onMotion(void* data, struct wl_pointer* p, uint32_t t, wl_fixed_t x, wl_fixed_t y)
{
    check(data);
    printf("motion %.0f %.0f\n", wl_fixed_to_double(x), wl_fixed_to_double(y));
}
static void onButton(void* data, struct wl_pointer* p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state)
{
    check(data);
    printf("button %u %s\n", button, state ? "down" : "up");
}
static void onAxis(void* data, struct wl_pointer* p, uint32_t t, uint32_t axis, wl_fixed_t value)
{
    check(data);
    printf("wheel\n");
}
static void onFrame(void* data, struct wl_pointer* p) { check(data); }
static void onSource(void* data, struct wl_pointer* p, uint32_t source) { printf("wheel source\n"); }
static void onStop(void* data, struct wl_pointer* p, uint32_t t, uint32_t axis) { printf("wheel stop\n"); }
static void onDiscrete(void* data, struct wl_pointer* p, uint32_t axis, int32_t steps) { printf("wheel steps\n"); }
static struct wl_pointer_listener pointerListener = {
    .enter = onEnter, .leave = onLeave, .motion = onMotion, .button = onButton, .axis = onAxis,
    .frame = onFrame, .axis_source = onSource, .axis_stop = onStop, .axis_discrete = onDiscrete};

static void onRelative(void* data, struct zwp_relative_pointer_v1* r, uint32_t high, uint32_t low, wl_fixed_t dx, wl_fixed_t dy, wl_fixed_t rx, wl_fixed_t ry)
{
    check(data);
    printf("relative %.0f %.0f\n", wl_fixed_to_double(dx), wl_fixed_to_double(dy));
}
static const struct zwp_relative_pointer_v1_listener relativeListener = {onRelative};

// the same through one function
static int dispatcher(const void* implementation, void* object, uint32_t opcode, const struct wl_message* message, union wl_argument* args)
{
    if (implementation != &magic || wl_proxy_get_user_data(object) != &magic)
    {
        printf("wrong implementation\n");
        exit(1);
    }
    if (object == keyboard)
    {
        if (strcmp(message->name, "keymap") == 0)
            close(args[1].h);
        else if (strcmp(message->name, "key") == 0)
            keyEvent(args[2].u, args[3].u);
    }
    else if (object == relative)
        printf("relative %.0f %.0f\n", wl_fixed_to_double(args[2].f), wl_fixed_to_double(args[3].f));
    else if (object == pointer)
    {
        if (strcmp(message->name, "enter") == 0)
            enterEvent(args[0].u, (struct wl_surface*) args[1].o, wl_fixed_to_double(args[2].f), wl_fixed_to_double(args[3].f));
        else if (strcmp(message->name, "leave") == 0)
            printf("leave\n");
        else if (strcmp(message->name, "motion") == 0)
            printf("motion %.0f %.0f\n", wl_fixed_to_double(args[1].f), wl_fixed_to_double(args[2].f));
        else if (strcmp(message->name, "button") == 0)
            printf("button %u %s\n", args[2].u, args[3].u ? "down" : "up");
        else if (strncmp(message->name, "axis", 4) == 0)
            printf("wheel\n");
    }
    else
        printf("wrong object\n");
    return 0;
}

static void listen(void* object, const void* listener)
{
    if (useDispatcher)
        wl_proxy_add_dispatcher(object, dispatcher, &magic, &magic);
    else
        wl_proxy_add_listener(object, (void (**)(void)) listener, &magic);
}

static void makeInput(int locks)
{
    if (relative)
        zwp_relative_pointer_v1_destroy(relative);
    if (lock)
        zwp_locked_pointer_v1_destroy(lock);
    relative = NULL;
    lock     = NULL;
    if (pointer)
        wl_pointer_release(pointer);
    if (keyboard)
        wl_keyboard_release(keyboard);
    keyboard = wl_seat_get_keyboard(seat);
    listen(keyboard, &keyboardListener);
    pointer = wl_seat_get_pointer(seat);
    listen(pointer, &pointerListener);
    if (locks)
    {
        relative = zwp_relative_pointer_manager_v1_get_relative_pointer(relativeManager, pointer);
        listen(relative, &relativeListener);
        lock = zwp_pointer_constraints_v1_lock_pointer(constraints, surface, pointer, NULL, ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT);
    }
}

static void onGlobal(void* data, struct wl_registry* registry, uint32_t name, const char* interface, uint32_t version)
{
    if (strcmp(interface, "wl_compositor") == 0)
        compositor = wl_registry_bind(registry, name, &wl_compositor_interface, 4);
    else if (strcmp(interface, "wl_seat") == 0 && !seat)
        seat = wl_registry_bind(registry, name, &wl_seat_interface, 5);
    else if (strcmp(interface, "xdg_wm_base") == 0)
        shell = wl_registry_bind(registry, name, &xdg_wm_base_interface, 1);
    else if (strcmp(interface, "zwp_pointer_constraints_v1") == 0)
        constraints = wl_registry_bind(registry, name, &zwp_pointer_constraints_v1_interface, 1);
    else if (strcmp(interface, "zwp_relative_pointer_manager_v1") == 0)
        relativeManager = wl_registry_bind(registry, name, &zwp_relative_pointer_manager_v1_interface, 1);
}
static void onGlobalRemove(void* data, struct wl_registry* registry, uint32_t name) {}
static const struct wl_registry_listener registryListener = {onGlobal, onGlobalRemove};

static void onPing(void* data, struct xdg_wm_base* s, uint32_t serial) { xdg_wm_base_pong(s, serial); }
static const struct xdg_wm_base_listener shellListener = {onPing};
static void onConfigure(void* data, struct xdg_surface* s, uint32_t serial)
{
    xdg_surface_ack_configure(s, serial);
    configured = 1;
}
static const struct xdg_surface_listener surfaceListener = {onConfigure};
static void onToplevel(void* data, struct xdg_toplevel* t, int32_t width, int32_t height, struct wl_array* states) {}
static void onClose(void* data, struct xdg_toplevel* t) { closed = 1; }
static const struct xdg_toplevel_listener toplevelListener = {onToplevel, onClose};

static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double) t.tv_sec + (double) t.tv_nsec / 1e9;
}

static double exitAfter;
static void*  exitThread(void* data)
{
    usleep((useconds_t) (exitAfter * 1e6));
    printf("done with exit()\n");
    fflush(stdout);
    endWith(0);
    return NULL;
}

static struct wl_display* churnDisplay;
static int                churnEnds;
static long               churned;

static void* churnThread(void* data)
{
    while (!__atomic_load_n(&churnEnds, __ATOMIC_ACQUIRE))
    {
        // some of its own memory has the size of the objects: what they leave behind is used again
        void* memory[8];
        for (int i = 0; i < 8; i++)
            memory[i] = malloc(80 + 8 * (size_t) i);
        makeInput(useLock);
        for (int i = 0; i < 8; i++)
        {
            memset(memory[i], 0xff, 80 + 8 * (size_t) i);
            free(memory[i]);
        }
        if (wl_display_roundtrip(churnDisplay) < 0)
        {
            printf("the connection is broken: %d\n", wl_display_get_error(churnDisplay));
            endWith(1);
        }
        churned++;
        // (the compositor sends every keyboard of the connection a keymap for each new one, with a file descriptor that waits
        // until vkPost's next frame: with thousands a second there would be too many)
        usleep(2500);
    }
    return NULL;
}

// what is destroyed at the end
static VkInstance       instance;
static VkDevice         device;
static VkSurfaceKHR     vkSurface;
static VkSwapchainKHR   swapchain;
static VkCommandPool    pool;
static VkSemaphore      acquired, drawn[8];
static uint32_t         imageCount;
static int              global;

static void destroyVulkan(void)
{
    if (!device)
        return;
    vkDeviceWaitIdle(device);
    for (uint32_t i = 0; i < imageCount; i++)
        vkDestroySemaphore(device, drawn[i], NULL);
    vkDestroySemaphore(device, acquired, NULL);
    vkDestroyCommandPool(device, pool, NULL);
    vkDestroySwapchainKHR(device, swapchain, NULL);
    vkDestroyDevice(device, NULL);
    vkDestroySurfaceKHR(instance, vkSurface, NULL);
    vkDestroyInstance(instance, NULL);
    if (global)
        printf("destroyed at the end\n");
}

static int run(int argc, char** argv);

int main(int argc, char** argv)
{
    int result;
    do
    {
        wantsRestart = 0;
        result       = run(argc, argv);
    } while (wantsRestart && result == 0);
    return result;
}

static int run(int argc, char** argv)
{
    double seconds = 60, again = 0;
    int    late = 1, scale = 1, churn = 0;
    setvbuf(stdout, NULL, _IOLBF, 0);
    for (int i = 1; i + 1 < argc; i += 2)
    {
        if (!strcmp(argv[i], "--lock"))
            useLock = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--dispatcher"))
            useDispatcher = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--hide"))
            hideCursor = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--again"))
            again = atof(argv[i + 1]);
        else if (!strcmp(argv[i], "--scale"))
            scale = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--churn"))
            churn = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--exit"))
            exitAfter = atof(argv[i + 1]);
        else if (!strcmp(argv[i], "--global"))
            global = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--late"))
            late = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--seconds"))
            seconds = atof(argv[i + 1]);
    }

    // (registered before any library of Vulkan is loaded: it runs after their destructors)
    if (global)
        atexit(destroyVulkan);
    struct wl_display* display = wl_display_connect(NULL);
    if (!display)
    {
        printf("no Wayland display\n");
        return 1;
    }
    struct wl_registry* registry = wl_display_get_registry(display);
    wl_registry_add_listener(registry, &registryListener, NULL);
    wl_display_roundtrip(display);
    if (!compositor || !seat || !shell || (useLock && (!constraints || !relativeManager)))
    {
        printf("the compositor lacks something\n");
        return 1;
    }
    xdg_wm_base_add_listener(shell, &shellListener, NULL);
    surface                         = wl_compositor_create_surface(compositor);
    struct xdg_surface*  xdgSurface = xdg_wm_base_get_xdg_surface(shell, surface);
    struct xdg_toplevel* toplevel   = xdg_surface_get_toplevel(xdgSurface);
    xdg_surface_add_listener(xdgSurface, &surfaceListener, NULL);
    xdg_toplevel_add_listener(toplevel, &toplevelListener, NULL);
    wl_surface_set_buffer_scale(surface, scale);
    xdg_toplevel_set_title(toplevel, "vkPost input test");
    makeInput(0);
    wl_surface_commit(surface);
    while (!configured && wl_display_dispatch(display) >= 0)
    {
    }

    const char*                instanceExtensions[] = {"VK_KHR_surface", "VK_KHR_wayland_surface"};
    const VkInstanceCreateInfo instanceInfo = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .enabledExtensionCount = 2, .ppEnabledExtensionNames = instanceExtensions};
    CHECK(vkCreateInstance(&instanceInfo, NULL, &instance));
    uint32_t         count = 1;
    VkPhysicalDevice gpu;
    CHECK(vkEnumeratePhysicalDevices(instance, &count, &gpu));
    const float                   priority   = 1.0f;
    const VkDeviceQueueCreateInfo queueInfo  = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    const char*                   deviceExtension = "VK_KHR_swapchain";
    const VkDeviceCreateInfo      deviceInfo = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &queueInfo,
                                                .enabledExtensionCount = 1, .ppEnabledExtensionNames = &deviceExtension};
    CHECK(vkCreateDevice(gpu, &deviceInfo, NULL, &device));
    VkQueue queue;
    vkGetDeviceQueue(device, 0, 0, &queue);

    const VkWaylandSurfaceCreateInfoKHR surfaceInfo = {.sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR, .display = display, .surface = surface};
    CHECK(vkCreateWaylandSurfaceKHR(instance, &surfaceInfo, NULL, &vkSurface));
    VkBool32 supported = VK_FALSE;
    CHECK(vkGetPhysicalDeviceSurfaceSupportKHR(gpu, 0, vkSurface, &supported));
    VkSurfaceCapabilitiesKHR capabilities;
    CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, vkSurface, &capabilities));
    const VkSwapchainCreateInfoKHR swapchainInfo = {.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, .surface = vkSurface, .minImageCount = capabilities.minImageCount,
        .imageFormat = VK_FORMAT_B8G8R8A8_UNORM, .imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, .imageExtent = {640, 480}, .imageArrayLayers = 1,
        .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, .preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
        .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, .presentMode = VK_PRESENT_MODE_FIFO_KHR, .clipped = VK_TRUE};
    CHECK(vkCreateSwapchainKHR(device, &swapchainInfo, NULL, &swapchain));
    VkImage images[8];
    count = 8;
    CHECK(vkGetSwapchainImagesKHR(device, swapchain, &count, images));

    const VkCommandPoolCreateInfo poolInfo = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT};
    CHECK(vkCreateCommandPool(device, &poolInfo, NULL, &pool));
    const VkCommandBufferAllocateInfo commandInfo = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .commandBufferCount = 1};
    VkCommandBuffer commands;
    CHECK(vkAllocateCommandBuffers(device, &commandInfo, &commands));
    const VkSemaphoreCreateInfo semaphoreInfo = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    imageCount = count;
    CHECK(vkCreateSemaphore(device, &semaphoreInfo, NULL, &acquired));
    for (uint32_t i = 0; i < count; i++)
        CHECK(vkCreateSemaphore(device, &semaphoreInfo, NULL, &drawn[i]));

    signal(SIGUSR1, onSignal);
    signal(SIGUSR2, onSignal);
    const double start = now();
    pthread_t    thread;
    for (int frame = 0; !closed && !wantsRestart && now() - start < seconds; frame++)
    {
        if (wantsChild)
        {
            wantsChild = 0;
            makeChild();
        }
        // the events, as a game reads them: before each frame
        if (!churn && frame % late == 0)
        {
            while (wl_display_prepare_read(display) != 0)
                wl_display_dispatch_pending(display);
            wl_display_flush(display);
            struct pollfd fd = {wl_display_get_fd(display), POLLIN, 0};
            if (poll(&fd, 1, 0) > 0)
                wl_display_read_events(display);
            else
                wl_display_cancel_read(display);
        }
        if (!churn && frame % late == 0 && wl_display_dispatch_pending(display) < 0)
        {
            printf("the connection is broken: %d\n", wl_display_get_error(display));
            endWith(1);
        }
        if (again > 0 && now() - start > again)
        {
            again = 0;
            makeInput(useLock);
            printf("new objects\n");
        }

        uint32_t index;
        CHECK(vkAcquireNextImageKHR(device, swapchain, UINT64_MAX, acquired, VK_NULL_HANDLE, &index));
        const VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        CHECK(vkBeginCommandBuffer(commands, &begin));
        const VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImageMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = images[index], .subresourceRange = range};
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &barrier);
        const VkClearColorValue color = {{0.1f, 0.3f, 0.5f, 1.0f}};
        vkCmdClearColorImage(commands, images[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &range);
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = 0;
        barrier.oldLayout     = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout     = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, NULL, 0, NULL, 1, &barrier);
        CHECK(vkEndCommandBuffer(commands));
        const VkPipelineStageFlags stage  = VK_PIPELINE_STAGE_TRANSFER_BIT;
        const VkSubmitInfo         submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = 1, .pWaitSemaphores = &acquired, .pWaitDstStageMask = &stage,
            .commandBufferCount = 1, .pCommandBuffers = &commands, .signalSemaphoreCount = 1, .pSignalSemaphores = &drawn[index]};
        CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
        const VkPresentInfoKHR present = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .waitSemaphoreCount = 1, .pWaitSemaphores = &drawn[index], .swapchainCount = 1,
            .pSwapchains = &swapchain, .pImageIndices = &index};
        CHECK(vkQueuePresentKHR(queue, &present));
        CHECK(vkQueueWaitIdle(queue));
        if (frame == 10)
        {
            // (a lock needs a window that is there)
            if (useLock)
                makeInput(1);
            printf("10 frames drawn\n");
            pthread_t end;
            if (exitAfter > 0 && pthread_create(&end, NULL, exitThread, NULL) != 0)
                return 1;
            churnDisplay = display;
            if (churn && pthread_create(&thread, NULL, churnThread, NULL) != 0)
                churn = 0;
        }
    }

    if (churn)
    {
        __atomic_store_n(&churnEnds, 1, __ATOMIC_RELEASE);
        pthread_join(thread, NULL);
        printf("%ld times new objects\n", churned);
    }
    if (global)
    {
        printf("done\n");
        return 0;
    }
    destroyVulkan();
    if (wantsRestart)
    {
        printf("without Vulkan\n");
        const double end = now() + 2;
        while (now() < end && wl_display_roundtrip(display) >= 0)
            usleep(20000);
        printf("a new connection\n");
    }
    // vkPost's library may be gone now, the objects are still there: their events have to go somewhere
    wl_display_roundtrip(display);
    makeInput(useLock);
    wl_display_roundtrip(display);
    xdg_toplevel_destroy(toplevel);
    xdg_surface_destroy(xdgSurface);
    wl_surface_destroy(surface);
    wl_display_disconnect(display);
    compositor      = NULL;
    seat            = NULL;
    shell           = NULL;
    constraints     = NULL;
    relativeManager = NULL;
    surface         = NULL;
    keyboard        = NULL;
    pointer         = NULL;
    relative        = NULL;
    lock            = NULL;
    device          = VK_NULL_HANDLE;
    configured      = 0;
    printf("done\n");
    return 0;
}
