#ifndef VULKAN_INCLUDE_HPP_INCLUDED
#define VULKAN_INCLUDE_HPP_INCLUDED

#define VK_NO_PROTOTYPES

#pragma GCC system_header
#include "vulkan/vulkan.h"
// only pointers to wl_display/wl_surface, no wayland headers needed
#include "vulkan/vulkan_wayland.h"
#include "vulkan/vk_layer.h"

// The X11 surfaces without the headers of Xlib and xcb (Xlib's names clash with vkPost's): the structures and
// functions of vulkan_xlib.h and vulkan_xcb.h, with void* for the connection
#ifndef VULKAN_XLIB_H_
struct VkXlibSurfaceCreateInfoKHR
{
    VkStructureType sType;
    const void*     pNext;
    VkFlags         flags;
    void*           dpy;
    unsigned long   window;
};
typedef VkResult(VKAPI_PTR* PFN_vkCreateXlibSurfaceKHR)(VkInstance, const VkXlibSurfaceCreateInfoKHR*, const VkAllocationCallbacks*, VkSurfaceKHR*);
#endif
#ifndef VULKAN_XCB_H_
struct VkXcbSurfaceCreateInfoKHR
{
    VkStructureType sType;
    const void*     pNext;
    VkFlags         flags;
    void*           connection;
    uint32_t        window;
};
typedef VkResult(VKAPI_PTR* PFN_vkCreateXcbSurfaceKHR)(VkInstance, const VkXcbSurfaceCreateInfoKHR*, const VkAllocationCallbacks*, VkSurfaceKHR*);
#endif

#include <stdexcept>
#include <string>

#include "logger.hpp"

namespace vkPost
{
    inline std::string fileName(const std::string& path)
    {
        return path.substr(path.rfind('/') + 1);
    }
} // namespace vkPost

#ifndef ASSERT_VULKAN
// A Vulkan call of vkPost's own that must work. Going on without what it should have made crashes the driver, so an error
// ends what vkPost is doing (guarded.hpp: an effect is left out, or vkPost turns itself off and the game goes on).
#define ASSERT_VULKAN(val) \
    if (val != VK_SUCCESS) \
    { \
        const std::string assertText = "a Vulkan call failed in " + vkPost::fileName(__FILE__) + ":" + std::to_string(__LINE__) + " with VkResult " + std::to_string(val); \
        if (val < 0) \
            throw std::runtime_error(assertText); \
        Logger::err(assertText); \
    }
#endif
namespace vkPost
{
    template<typename DispatchableType, typename SuperDispatchableType>
    inline void initializeDispatchTable(DispatchableType dispatchableObject, SuperDispatchableType source)
    {
        *reinterpret_cast<void**>(dispatchableObject) = *reinterpret_cast<void**>(source);
    }
} // namespace vkPost

#endif // VULKAN_INCLUDE_HPP_INCLUDED
