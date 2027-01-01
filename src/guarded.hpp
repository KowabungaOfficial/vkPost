#pragma once

#include <exception>
#include <string>
#include <type_traits>

#include <cxxabi.h>

#include "crash_guard.hpp"
#include "vulkan_include.hpp"

namespace vkPost
{
    // vkPost gives up for this run: the reason goes into a crash log, the game goes on without effects
    void turnOff(const char* where, const std::string& why);

    // Runs f; an error in it (a C++ exception, also of a Vulkan call that failed, see ASSERT_VULKAN) goes to failed(what)
    // and never further: above vkPost there are the game, the Vulkan loader and Wine, which an exception would end.
    template<typename F, typename Failed>
    auto caught(F&& f, Failed&& failed) -> decltype(f())
    {
        try
        {
            return f();
        }
        catch (abi::__forced_unwind&)
        {
            throw; // not an error: the thread is being cancelled
        }
        catch (const std::exception& e)
        {
            return failed(std::string(e.what()));
        }
        catch (...)
        {
            return failed(std::string("an unknown error"));
        }
    }

    // The same for f's crashes too (crash_guard.hpp). A few microseconds: for each frame, not for each command. After a crash
    // f's locks stay locked and its objects as they were: crashHappened() says so.
    template<typename F, typename Failed>
    auto contained(F&& f, Failed&& failed) -> decltype(f())
    {
        CrashSection section;
        if (section.armed() && sigsetjmp(section.environment, 1))
            return failed(section.crashed());
        return caught(f, failed);
    }

    // Runs f when its scope is left with an exception
    template<typename F>
    struct OnException
    {
        F   f;
        int before = std::uncaught_exceptions();

        ~OnException()
        {
            if (std::uncaught_exceptions() > before)
                f();
        }
    };
    template<typename F>
    OnException(F) -> OnException<F>;

    // Hooks that leave everything as it was when they fail: they run again, with vkPost turned off. What they make is what the
    // game can't do without, and it's made as the game asked for it then.
    template<auto Hook>
    constexpr bool runsAgain = false;

    // The function the game gets for a hook of vkPost (&Guarded<&vkPost_CreateImage, name>::call): the last resort, hooks
    // that can do better when something fails do it themselves
    template<auto Hook, const char* name>
    struct Guarded;

    template<typename Result, typename... Args, Result(VKAPI_PTR* Hook)(Args...), const char* name>
    struct Guarded<Hook, name>
    {
        static VKAPI_ATTR Result VKAPI_CALL call(Args... args)
        {
            return caught([&]() -> Result { return Hook(args...); },
                          [&](const std::string& what) -> Result {
                              turnOff(name, what);
                              if constexpr (runsAgain<Hook>)
                                  return caught([&]() -> Result { return Hook(args...); },
                                                [](const std::string&) -> Result { return VK_ERROR_OUT_OF_HOST_MEMORY; });
                              else if constexpr (std::is_same_v<Result, VkResult>)
                                  return VK_ERROR_OUT_OF_HOST_MEMORY;
                              else if constexpr (!std::is_void_v<Result>)
                                  return Result();
                          });
        }
    };
} // namespace vkPost
