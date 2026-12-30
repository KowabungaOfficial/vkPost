#pragma once

namespace vkPost
{
    // What vkPost has to do before the program ends or its library is unloaded: the Vulkan layer and the OpenGL library
    // have one each. Called once, after the destructors of the program's own global objects; other threads may still draw.
    void finishAtEnd();
} // namespace vkPost
