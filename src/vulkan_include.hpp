#ifndef VULKAN_INCLUDE_HPP_INCLUDED
#define VULKAN_INCLUDE_HPP_INCLUDED

#define VK_NO_PROTOTYPES

#pragma GCC system_header
#include "vulkan/vulkan.h"
// only pointers to wl_display/wl_surface, no wayland headers needed
#include "vulkan/vulkan_wayland.h"
#include "vulkan/vk_layer.h"

#include <string>

#include "logger.hpp"

#ifndef ASSERT_VULKAN
#define ASSERT_VULKAN(val) \
    if (val != VK_SUCCESS) \
    { \
        Logger::err("ASSERT_VULKAN failed in " + std::string(__FILE__) + " : " + std::to_string(__LINE__) + "; " + std::to_string(val)); \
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
