#ifndef IMAGE_VIEW_HPP_INCLUDED
#define IMAGE_VIEW_HPP_INCLUDED
#include <vector>
#include <fstream>
#include <string>
#include <iostream>
#include <vector>
#include <memory>

#include "vulkan_include.hpp"

#include "logical_device.hpp"

namespace vkPost
{
    std::vector<VkImageView> createImageViews(LogicalDevice*       pLogicalDevice,
                                              VkFormat             format,
                                              std::vector<VkImage> images,
                                              VkImageViewType      viewType   = VK_IMAGE_VIEW_TYPE_2D,
                                              VkImageAspectFlags   aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                              uint32_t             mipLevels  = 1,
                                              uint32_t             baseLevel  = 0,
                                              VkImageUsageFlags    usage      = 0); // 0: the image's usage
}

#endif // IMAGE_VIEW_HPP_INCLUDED
