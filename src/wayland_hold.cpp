#include "wayland_hold.hpp"

#include "logger.hpp"
#include "program_end.hpp"

// only the types: nothing of libwayland-client is linked, see keyboard_input_wayland.cpp
#include <wayland-util.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>

#include <dlfcn.h>
#include <fcntl.h>
#include <sys/uio.h>
#include <unistd.h>

namespace vkPost
{
    namespace
    {
        using Function = void (*)();

        // struct wl_proxy begins with struct wl_object: the interface, the game's functions, the id, then the connection
        constexpr size_t interfaceWord = 0, implementationWord = 1, idWord = 2, displayWord = 3;
        constexpr size_t proxyWords     = 12; // as many as there are up to the dispatcher in every version, and some more
        constexpr size_t maxEvents      = 32;
        constexpr size_t maxCodes       = 768; // KEY_CNT of linux/input-event-codes.h, buttons are among them
        constexpr size_t   maxHeld      = 64;
        constexpr uint64_t heldMagic    = 0x7441a0d5b9e2c36full;

        enum class Kind
        {
            Keyboard,
            Pointer,
            RelativePointer,
            LockedPointer,
            Other,
        };

        struct Codes
        {
            std::atomic<uint32_t> words[maxCodes / 32] = {};

            bool test(uint32_t code) const
            {
                return code < maxCodes && (words[code / 32].load(std::memory_order_relaxed) >> (code % 32) & 1);
            }
            void set(uint32_t code)
            {
                if (code < maxCodes)
                    words[code / 32].fetch_or(1u << (code % 32), std::memory_order_relaxed);
            }
            void clear(uint32_t code)
            {
                if (code < maxCodes)
                    words[code / 32].fetch_and(~(1u << (code % 32)), std::memory_order_relaxed);
            }
            void clearAll()
            {
                for (auto& word : words)
                    word.store(0, std::memory_order_relaxed);
            }
        };

        // What the game set for one of its objects. Never freed: a thread of the game may be about to call it.
        // The first three are found from the address of functions by another vkPost in the same process (the Vulkan layer and
        // the OpenGL library): each may have put itself in front of the other.
        struct Held
        {
            uint64_t             magic                = heldMagic;
            uintptr_t            below                = 0;  // what was in the object before
            Function             functions[maxEvents] = {}; // what libwayland calls: the game's, vkPost's for some
            Function             original[maxEvents]  = {};
            wl_dispatcher_func_t dispatcher           = nullptr; // the game's, if it has one instead of functions
            const wl_interface*  interface            = nullptr;
            uint32_t             version              = 0;
            Kind                 kind                 = Kind::Other;
            Codes                swallowed; // the keys and buttons whose press the game didn't get
            uint32_t             cursorSeen = 0;
        };

        struct Entry
        {
            std::atomic<wl_proxy*> proxy{nullptr};
            std::atomic<Held*>     held{nullptr};
        };

        // the game's threads read all of this without locks
        Entry                 entries[maxHeld];
        std::atomic<size_t>   entryCount{0};
        std::atomic<bool>     holding{false};
        // The events that were for the menu, by the numbers the compositor gave them: a game may read them only later. The
        // last time it was open and the time before
        struct Span
        {
            std::atomic<bool>     known{false};
            std::atomic<uint32_t> after{0}, last{0};

            bool has(uint32_t serial) const
            {
                return known.load(std::memory_order_acquire) && int32_t(serial - after.load(std::memory_order_relaxed)) > 0
                       && int32_t(serial - last.load(std::memory_order_relaxed)) <= 0;
            }
        };
        Span                  spans[2];
        std::atomic<bool>     beginKnown{false};
        std::atomic<uint32_t> beginSerial{0};
        Codes                 menuCodes;
        std::atomic<bool>     locked{false};
        // the movements, 24.8 fixed point, and the object they are counted from (a game may have more than one)
        std::atomic<int64_t>   motionX{0}, motionY{0};
        std::atomic<wl_proxy*> motionFrom{nullptr};
        // restoreCursor()
        std::atomic<uint32_t>    cursorWanted{0};
        std::atomic<uint32_t>    cursorSerial{0};
        std::atomic<wl_surface*> cursorSurface{nullptr};
        std::atomic<int32_t>     cursorX{0}, cursorY{0};

        // set by attach(), used by the thread that shows the menu
        struct Library
        {
            wl_display* display                     = nullptr;
            size_t      mapWord                     = 0; // where the table of the objects is in struct wl_display
            size_t      dispatcherWord              = 0;
            size_t      userDataWord                = 0;
            size_t      versionWord                 = 0;
            const char* (*getClass)(wl_proxy*)      = nullptr;
            uint32_t (*getId)(wl_proxy*)            = nullptr;
            uint32_t (*getVersion)(wl_proxy*)       = nullptr;
            const void* (*getListener)(wl_proxy*)   = nullptr;
            int (*addDispatcher)(wl_proxy*, wl_dispatcher_func_t, const void*, void*) = nullptr;
            // the names of the interfaces that were seen (a program has a few copies of them)
            std::map<const void*, Kind> kinds;
        };
        Library library;

        // Copies memory that may not be there: false instead of a crash
        bool readMemory(const void* from, void* to, size_t size)
        {
            iovec         local  = {to, size};
            iovec         remote = {const_cast<void*>(from), size};
            const ssize_t done   = process_vm_readv(getpid(), &local, 1, &remote, 1, 0);
            if (done >= 0)
                return size_t(done) == size;
            if (errno != ENOSYS && errno != EPERM)
                return false;
            // a sandbox without that call: write() checks the memory as well
            int pipes[2];
            if (pipe2(pipes, O_CLOEXEC | O_NONBLOCK) != 0)
                return false;
            bool ok = true;
            for (size_t at = 0; ok && at < size;)
            {
                const size_t part = std::min<size_t>(size - at, 4096);
                ok = write(pipes[1], static_cast<const char*>(from) + at, part) == ssize_t(part)
                     && read(pipes[0], static_cast<char*>(to) + at, part) == ssize_t(part);
                at += part;
            }
            close(pipes[0]);
            close(pipes[1]);
            return ok;
        }

        // the words of an object up to the last one that is used (what comes after it may be the end of the memory)
        bool readObject(const void* proxy, uintptr_t (&words)[proxyWords])
        {
            return readMemory(proxy, words, (std::max({library.dispatcherWord, library.userDataWord, library.versionWord}) + 1) * sizeof(uintptr_t));
        }

        Held* heldOf(const void* proxy)
        {
            const size_t count = entryCount.load(std::memory_order_acquire);
            for (size_t i = 0; i < count; i++)
                if (entries[i].proxy.load(std::memory_order_acquire) == proxy)
                    return entries[i].held.load(std::memory_order_acquire);
            return nullptr;
        }

        // ---- what decides whether the game gets an event

        bool isHeld(uint32_t serial)
        {
            if (holding.load(std::memory_order_acquire)
                && (!beginKnown.load(std::memory_order_relaxed) || int32_t(serial - beginSerial.load(std::memory_order_relaxed)) > 0))
                return true;
            return spans[0].has(serial) || spans[1].has(serial);
        }

        // state: 0 released, 1 pressed, 2 repeated by the compositor
        bool swallowsPress(Held& held, uint32_t serial, uint32_t code, uint32_t state, bool ofMenu)
        {
            if (state == 0 || state == 2)
            {
                const bool pressWas = held.swallowed.test(code);
                if (state == 0)
                    held.swallowed.clear(code);
                return pressWas;
            }
            if (ofMenu && code < maxCodes && isHeld(serial))
            {
                held.swallowed.set(code);
                return true;
            }
            held.swallowed.clear(code);
            return false;
        }

        bool swallowsMotion(const void* proxy, int32_t dx, int32_t dy)
        {
            if (!holding.load(std::memory_order_acquire))
                return false;
            wl_proxy* first = nullptr;
            wl_proxy* self  = static_cast<wl_proxy*>(const_cast<void*>(proxy));
            if (motionFrom.compare_exchange_strong(first, self) || first == self)
            {
                motionX.fetch_add(dx, std::memory_order_relaxed);
                motionY.fetch_add(dy, std::memory_order_relaxed);
            }
            return true;
        }

        // ---- the functions that are called for the game's

        template<typename... Args>
        void forward(const Held& held, uint32_t event, void* data, wl_proxy* proxy, Args... args)
        {
            if (held.original[event])
                reinterpret_cast<void (*)(void*, wl_proxy*, Args...)>(held.original[event])(data, proxy, args...);
        }

        // wl_keyboard.key
        void keyboardKey(void* data, wl_proxy* proxy, uint32_t serial, uint32_t time, uint32_t key, uint32_t state)
        {
            Held* held = heldOf(proxy);
            if (held && !swallowsPress(*held, serial, key, state, menuCodes.test(key)))
                forward(*held, 3, data, proxy, serial, time, key, state);
        }

        // wl_pointer's events, as their number is in the protocol
        enum : uint32_t
        {
            pointerEnter  = 0,
            pointerLeave  = 1,
            pointerMotion = 2,
            pointerButton = 3,
            pointerAxis   = 4,
            pointerFrame  = 5,
        };

        // sends an event to the game that the compositor didn't send
        void sendToGame(const Held& held, void* data, wl_proxy* proxy, uint32_t event, wl_argument* args)
        {
            if (held.dispatcher)
            {
                held.dispatcher(data, proxy, event, &held.interface->events[event], args);
                return;
            }
            if (event == pointerEnter)
                forward(held, event, data, proxy, args[0].u, reinterpret_cast<wl_surface*>(args[1].o), args[2].f, args[3].f);
            else if (event == pointerLeave)
                forward(held, event, data, proxy, args[0].u, reinterpret_cast<wl_surface*>(args[1].o));
            else if (event == pointerFrame)
                forward(held, event, data, proxy);
        }

        // data: the game's own, or what its dispatcher gets as its implementation
        void restoreGameCursor(Held& held, void* data, wl_proxy* proxy)
        {
            const uint32_t wanted = cursorWanted.load(std::memory_order_acquire);
            if (held.cursorSeen == wanted)
                return;
            held.cursorSeen     = wanted;
            wl_surface* surface = cursorSurface.load(std::memory_order_relaxed);
            if (!surface)
                return;
            wl_argument args[4] = {};
            args[0].u           = cursorSerial.load(std::memory_order_relaxed);
            args[1].o           = reinterpret_cast<wl_object*>(surface);
            sendToGame(held, data, proxy, pointerLeave, args);
            if (held.version >= 5)
                sendToGame(held, data, proxy, pointerFrame, args);
            args[0].u = cursorSerial.load(std::memory_order_relaxed);
            args[1].o = reinterpret_cast<wl_object*>(surface);
            args[2].f = cursorX.load(std::memory_order_relaxed);
            args[3].f = cursorY.load(std::memory_order_relaxed);
            sendToGame(held, data, proxy, pointerEnter, args);
            if (held.version >= 5)
                sendToGame(held, data, proxy, pointerFrame, args);
        }

        // an enter or leave of the compositor's: the game sets its pointer image itself then
        void cursorIsGames(Held& held)
        {
            held.cursorSeen = cursorWanted.load(std::memory_order_acquire);
        }

        void pointerEntered(void* data, wl_proxy* proxy, uint32_t serial, wl_surface* surface, wl_fixed_t x, wl_fixed_t y)
        {
            if (Held* held = heldOf(proxy))
            {
                cursorIsGames(*held);
                forward(*held, pointerEnter, data, proxy, serial, surface, x, y);
            }
        }

        void pointerLeft(void* data, wl_proxy* proxy, uint32_t serial, wl_surface* surface)
        {
            if (Held* held = heldOf(proxy))
            {
                cursorIsGames(*held);
                forward(*held, pointerLeave, data, proxy, serial, surface);
            }
        }

        void pointerMoved(void* data, wl_proxy* proxy, uint32_t time, wl_fixed_t x, wl_fixed_t y)
        {
            Held* held = heldOf(proxy);
            if (!held || holding.load(std::memory_order_acquire))
                return;
            restoreGameCursor(*held, data, proxy);
            forward(*held, pointerMotion, data, proxy, time, x, y);
        }

        void pointerPressed(void* data, wl_proxy* proxy, uint32_t serial, uint32_t time, uint32_t button, uint32_t state)
        {
            Held* held = heldOf(proxy);
            if (!held || swallowsPress(*held, serial, button, state ? 1 : 0, true))
                return;
            if (!holding.load(std::memory_order_acquire))
                restoreGameCursor(*held, data, proxy);
            forward(*held, pointerButton, data, proxy, serial, time, button, state);
        }

        void pointerScrolled(void* data, wl_proxy* proxy, uint32_t time, uint32_t axis, wl_fixed_t value)
        {
            Held* held = heldOf(proxy);
            if (held && !holding.load(std::memory_order_acquire))
                forward(*held, pointerAxis, data, proxy, time, axis, value);
        }

        // the other events of the wheel: axis_source (one number), axis_stop, axis_discrete, axis_value120 and
        // axis_relative_direction (two)
        void pointerWheelSource(void* data, wl_proxy* proxy, uint32_t source)
        {
            Held* held = heldOf(proxy);
            if (held && !holding.load(std::memory_order_acquire))
                forward(*held, 6, data, proxy, source);
        }

        template<uint32_t event>
        void pointerWheel(void* data, wl_proxy* proxy, uint32_t first, uint32_t second)
        {
            Held* held = heldOf(proxy);
            if (held && !holding.load(std::memory_order_acquire))
                forward(*held, event, data, proxy, first, second);
        }

        // zwp_relative_pointer_v1.relative_motion
        void relativeMotion(void* data, wl_proxy* proxy, uint32_t timeHigh, uint32_t timeLow, wl_fixed_t dx, wl_fixed_t dy, wl_fixed_t rawX,
                            wl_fixed_t rawY)
        {
            Held* held = heldOf(proxy);
            if (held && !swallowsMotion(proxy, dx, dy))
                forward(*held, 0, data, proxy, timeHigh, timeLow, dx, dy, rawX, rawY);
        }

        // the same for programs that have one function for all events of an object (Rust's and C++'s Wayland libraries)
        int dispatch(const void* implementation, void* target, uint32_t event, const wl_message* message, wl_argument* args)
        {
            Held* held = heldOf(target);
            if (!held || !held->dispatcher)
                return 0;
            bool swallow = false;
            if (held->kind == Kind::Keyboard && event == 3)
                swallow = swallowsPress(*held, args[0].u, args[2].u, args[3].u, menuCodes.test(args[2].u));
            else if (held->kind == Kind::RelativePointer && event == 0)
                swallow = swallowsMotion(target, args[2].f, args[3].f);
            else if (held->kind == Kind::Pointer)
            {
                const bool now = holding.load(std::memory_order_acquire);
                if (event == pointerEnter || event == pointerLeave)
                    cursorIsGames(*held);
                else if (event == pointerButton)
                    swallow = swallowsPress(*held, args[0].u, args[2].u, args[3].u ? 1 : 0, true);
                else if (event != pointerFrame && event <= 10)
                    swallow = now;
                if (!swallow && !now && (event == pointerMotion || event == pointerButton))
                    restoreGameCursor(*held, const_cast<void*>(implementation), static_cast<wl_proxy*>(target));
            }
            return swallow ? 0 : held->dispatcher(implementation, target, event, message, args);
        }

        // whether an event has the arguments vkPost's function takes (the version it came with is a number before them)
        bool hasArguments(const wl_interface* interface, uint32_t event, const char* arguments)
        {
            std::string signature = interface->events[event].signature;
            signature.erase(std::remove_if(signature.begin(), signature.end(), [](char c) { return c == '?' || (c >= '0' && c <= '9'); }),
                            signature.end());
            return signature == arguments;
        }

        // vkPost's functions in place of the game's; false if the interface isn't the one that is known
        bool replaceFunctions(Held& held)
        {
            struct Replacement
            {
                uint32_t    event;
                const char* arguments;
                Function    function;
                bool        needed;
            };
            std::vector<Replacement> replacements;
            if (held.kind == Kind::Keyboard)
                replacements = {{3, "uuuu", reinterpret_cast<Function>(keyboardKey), true}};
            else if (held.kind == Kind::RelativePointer)
                replacements = {{0, "uuffff", reinterpret_cast<Function>(relativeMotion), true}};
            else
                replacements = {
                    {pointerEnter, "uoff", reinterpret_cast<Function>(pointerEntered), true},
                    {pointerLeave, "uo", reinterpret_cast<Function>(pointerLeft), true},
                    {pointerMotion, "uff", reinterpret_cast<Function>(pointerMoved), true},
                    {pointerButton, "uuuu", reinterpret_cast<Function>(pointerPressed), true},
                    {pointerAxis, "uuf", reinterpret_cast<Function>(pointerScrolled), true},
                    {6, "u", reinterpret_cast<Function>(pointerWheelSource), false},
                    {7, "uu", reinterpret_cast<Function>(pointerWheel<7>), false},
                    {8, "ui", reinterpret_cast<Function>(pointerWheel<8>), false},
                    {9, "ui", reinterpret_cast<Function>(pointerWheel<9>), false},
                    {10, "uu", reinterpret_cast<Function>(pointerWheel<10>), false},
                };
            for (const Replacement& r : replacements)
            {
                if (r.event >= uint32_t(held.interface->event_count))
                {
                    if (r.needed)
                        return false;
                    continue;
                }
                if (!hasArguments(held.interface, r.event, r.arguments))
                    return false;
                // (a function the game left out stays left out: it is never called, or the game would crash without vkPost)
                if (held.original[r.event])
                    held.functions[r.event] = r.function;
            }
            return true;
        }

        // attach() looks for it in a wl_proxy to find out where the dispatcher is; never called
        int probeDispatcher(const void*, void*, uint32_t, const wl_message*, wl_argument*)
        {
            return 0;
        }

        // the objects of the connection: the address of the object with each id (0: none, or one that is gone)
        std::vector<uintptr_t> readObjects(size_t mapWord)
        {
            // struct wl_array: size, allocated, data
            uintptr_t array[3] = {};
            if (!readMemory(reinterpret_cast<const uintptr_t*>(library.display) + mapWord, array, sizeof(array)))
                return {};
            const size_t size = array[0], allocated = array[1];
            if (size == 0 || size > allocated || allocated > (size_t(1) << 26) || size % sizeof(uintptr_t) || !array[2] || array[2] % sizeof(uintptr_t))
                return {};
            std::vector<uintptr_t> objects(size / sizeof(uintptr_t));
            if (!readMemory(reinterpret_cast<const void*>(array[2]), objects.data(), size))
                return {};
            // the lowest bit: a free place or an object the game has destroyed, the next one is a flag
            for (uintptr_t& object : objects)
                object = object & 3 ? 0 : object;
            return objects;
        }

        Kind kindOf(const void* interface)
        {
            const auto known = library.kinds.find(interface);
            if (known != library.kinds.end())
                return known->second;
            Kind         kind = Kind::Other;
            wl_interface copy = {};
            char         name[32] = {};
            if (!readMemory(interface, &copy, sizeof(copy)))
                return kind; // not remembered: garbage, or a place that is used later
            // (the names are short strings in read-only memory: up to the end of the page they are in)
            const size_t inPage = 4096 - reinterpret_cast<uintptr_t>(copy.name) % 4096;
            const size_t first  = std::min(inPage, sizeof(name) - 1);
            if (!readMemory(copy.name, name, first))
                return kind;
            if (!std::memchr(name, 0, first) && first < sizeof(name) - 1)
                readMemory(copy.name + first, name + first, sizeof(name) - 1 - first);
            if (!std::strcmp(name, "wl_keyboard"))
                kind = Kind::Keyboard;
            else if (!std::strcmp(name, "wl_pointer"))
                kind = Kind::Pointer;
            else if (!std::strcmp(name, "zwp_relative_pointer_v1"))
                kind = Kind::RelativePointer;
            else if (!std::strcmp(name, "zwp_locked_pointer_v1"))
                kind = Kind::LockedPointer;
            library.kinds[interface] = kind;
            return kind;
        }

        // whether libwayland may still call vkPost for this object: words is the object's memory as it is now
        bool isInFront(const Held& held, const uintptr_t (&words)[proxyWords])
        {
            if (held.dispatcher)
            {
                const uintptr_t now = words[library.dispatcherWord];
                uintptr_t       before;
                std::memcpy(&before, &held.dispatcher, sizeof(before));
                // (something else than the game's and vkPost's: another vkPost in front of this one)
                return now && now != before && words[interfaceWord] == reinterpret_cast<uintptr_t>(held.interface);
            }
            uintptr_t table = words[implementationWord];
            for (int depth = 0; depth < 4 && table; depth++)
            {
                if (table == reinterpret_cast<uintptr_t>(held.functions))
                    return true;
                uintptr_t head[(offsetof(Held, functions)) / sizeof(uintptr_t)] = {};
                uint64_t  magic                                                = 0;
                if (!readMemory(reinterpret_cast<const char*>(table) - offsetof(Held, functions), head, sizeof(head)))
                    return false;
                std::memcpy(&magic, head, sizeof(magic));
                if (magic != heldMagic)
                    return false;
                table = head[offsetof(Held, below) / sizeof(uintptr_t)];
            }
            return false;
        }

        // Replaces a word of an object of the game if it still is what was read. libwayland has no way to keep a thread of the
        // game from destroying the object right now. Then this is a word of memory that has just been freed: it is changed
        // only if it still has the value from the object, so it is what the object left behind and nobody's data (the
        // allocator uses the first words itself), and hold() puts it back. The sanitizers would report it all the same.
        __attribute__((no_sanitize("address", "thread"), noinline)) bool exchangeWord(wl_proxy* proxy, size_t word, uintptr_t from, uintptr_t to)
        {
            return __atomic_compare_exchange_n(reinterpret_cast<uintptr_t*>(proxy) + word, &from, to, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
        }

        // puts vkPost between libwayland and the game for one object
        bool hold(wl_proxy* proxy, const uintptr_t (&words)[proxyWords], Kind kind)
        {
            const uintptr_t implementation = words[implementationWord];
            uintptr_t       dispatcher     = words[library.dispatcherWord];
            const Held*     before = heldOf(proxy);
            if (before && isInFront(*before, words))
                return true;
            // the object vkPost was put in front of was another one, that has been destroyed at that moment, and this one has
            // got its place and the same dispatcher: the game's, not vkPost's, is what is called for it
            const bool replaced = dispatcher == reinterpret_cast<uintptr_t>(dispatch);
            if (replaced)
            {
                if (!before || !before->dispatcher)
                    return false;
                std::memcpy(&dispatcher, &before->dispatcher, sizeof(dispatcher));
            }
            // no listener yet
            if (!implementation && !dispatcher)
                return false;

            auto held       = std::make_unique<Held>();
            held->kind      = kind;
            held->interface = reinterpret_cast<const wl_interface*>(words[interfaceWord]);
            held->version   = uint32_t(words[library.versionWord]);
            if (held->interface->event_count < 1 || held->interface->event_count > int(maxEvents))
                return false;
            if (dispatcher)
            {
                std::memcpy(&held->dispatcher, &dispatcher, sizeof(dispatcher));
                // the events have to be the known ones for a dispatcher too
                std::fill(std::begin(held->original), std::end(held->original), reinterpret_cast<Function>(probeDispatcher));
                if (!replaceFunctions(*held))
                    return false;
            }
            else
            {
                // (the game's table may be shorter than what this libwayland knows: it is what is read of it that counts)
                size_t count = size_t(held->interface->event_count);
                while (count > 0 && !readMemory(reinterpret_cast<const void*>(implementation), held->original, count * sizeof(Function)))
                    count--;
                std::memcpy(held->functions, held->original, sizeof(held->functions));
                if (!replaceFunctions(*held))
                    return false;
            }
            held->below      = dispatcher ? dispatcher : implementation;
            held->cursorSeen = cursorWanted.load(std::memory_order_acquire);

            // It is known before libwayland can call it: the place of an object that was at this address, or a new one. When
            // all are taken, one whose object isn't there anymore
            const size_t count = entryCount.load(std::memory_order_relaxed);
            size_t       at    = 0;
            while (at < count && entries[at].proxy.load(std::memory_order_relaxed) != proxy)
                at++;
            if (at >= maxHeld)
            {
                for (at = 0; at < maxHeld; at++)
                {
                    uintptr_t   old[proxyWords] = {};
                    const void* object          = entries[at].proxy.load(std::memory_order_relaxed);
                    if (!object || !readObject(object, old) || !isInFront(*entries[at].held.load(std::memory_order_relaxed), old))
                        break;
                }
                if (at >= maxHeld)
                    return false;
            }
            Held* published = held.release();
            entries[at].held.store(published, std::memory_order_release);
            entries[at].proxy.store(proxy, std::memory_order_release);
            if (at == count)
                entryCount.store(count + 1, std::memory_order_release);

            if (replaced)
                return true;
            const size_t    word = dispatcher ? library.dispatcherWord : implementationWord;
            const uintptr_t game = dispatcher ? dispatcher : implementation;
            const uintptr_t own  = dispatcher ? reinterpret_cast<uintptr_t>(dispatch) : reinterpret_cast<uintptr_t>(published->functions);
            if (!exchangeWord(proxy, word, game, own))
                return false;
            // the game has destroyed it meanwhile
            const std::vector<uintptr_t> objects = readObjects(library.mapWord);
            const size_t                 id      = size_t(uint32_t(words[idWord]));
            if (id >= objects.size() || objects[id] != reinterpret_cast<uintptr_t>(proxy))
            {
                exchangeWord(proxy, word, own, game);
                return false;
            }
            return true;
        }
    } // namespace

    void* waylandHold::ownMark()
    {
        static uint64_t mark = heldMagic;
        return &mark;
    }

    bool waylandHold::attach(void* wayland, wl_display* display, const std::vector<wl_proxy*>& own, wl_proxy* callback)
    {
        library         = Library();
        library.display = display;
        auto load       = [&](const char* name, auto& function) {
            void* symbol = dlsym(wayland, name);
            std::memcpy(&function, &symbol, sizeof(symbol));
            return symbol != nullptr;
        };
        std::string problem;
#if VKPOST_TESTS
        if (std::getenv("VKPOST_TEST_NO_WAYLAND_HOLD"))
            problem = "in a test";
#endif
        if (!problem.empty())
        {
        }
        else if (!load("wl_proxy_get_class", library.getClass) || !load("wl_proxy_get_id", library.getId) || !load("wl_proxy_get_version", library.getVersion)
            || !load("wl_proxy_get_listener", library.getListener) || !load("wl_proxy_add_dispatcher", library.addDispatcher))
            problem = "it is too old";

        // the beginning of an object, with vkPost's own ones
        for (size_t i = 0; problem.empty() && i < own.size(); i++)
        {
            uintptr_t words[proxyWords] = {};
            const wl_interface* interface = nullptr;
            if (!readMemory(own[i], words, sizeof(words)))
                problem = "its objects can't be read";
            else if (interface = reinterpret_cast<const wl_interface*>(words[interfaceWord]);
                     words[implementationWord] != reinterpret_cast<uintptr_t>(library.getListener(own[i]))
                     || uint32_t(words[idWord]) != library.getId(own[i]) || words[displayWord] != reinterpret_cast<uintptr_t>(display)
                     || interface->name != library.getClass(own[i]))
                problem = "its objects look different";
        }
        // where the dispatcher and the user data are: words of an object that has just been given them
        if (problem.empty())
        {
            static int implementation = 0, userData = 0;
            uintptr_t  words[proxyWords] = {};
            if (library.addDispatcher(callback, probeDispatcher, &implementation, &userData) != 0 || !readMemory(callback, words, sizeof(words))
                || words[implementationWord] != reinterpret_cast<uintptr_t>(&implementation))
                problem = "an object's dispatcher can't be set";
            for (size_t i = displayWord + 1; i < proxyWords; i++)
            {
                if (words[i] == reinterpret_cast<uintptr_t>(probeDispatcher))
                    library.dispatcherWord = i;
                if (words[i] == reinterpret_cast<uintptr_t>(&userData))
                    library.userDataWord = i;
            }
            if (problem.empty() && (!library.dispatcherWord || !library.userDataWord))
                problem = "its dispatchers are elsewhere";
        }
        // where the version is: a number that is right for all of them (vkPost's have different ones)
        for (size_t word = displayWord + 1; problem.empty() && word < proxyWords && !library.versionWord; word++)
        {
            bool all = true;
            for (wl_proxy* proxy : own)
            {
                uintptr_t words[proxyWords] = {};
                all = all && readMemory(proxy, words, sizeof(words)) && uint32_t(words[word]) == library.getVersion(proxy);
            }
            if (all)
                library.versionWord = word;
        }
        if (problem.empty() && !library.versionWord)
            problem = "its versions are elsewhere";
        // the table of the objects: the array that has the connection itself as number 1 and vkPost's objects with their ids
        if (problem.empty())
        {
            for (size_t word = displayWord + 1; word < 128 && !library.mapWord; word++)
            {
                const std::vector<uintptr_t> objects = readObjects(word);
                bool all = own.size() >= 2 && objects.size() > 1 && objects[1] == reinterpret_cast<uintptr_t>(display);
                for (wl_proxy* proxy : own)
                    all = all && library.getId(proxy) < objects.size() && objects[library.getId(proxy)] == reinterpret_cast<uintptr_t>(proxy);
                if (all)
                    library.mapWord = word;
            }
            if (!library.mapWord)
                problem = "the table of its objects isn't where it is looked for";
        }
        if (!problem.empty())
        {
            Logger::warn("the settings menu's keys and clicks reach the game too: libwayland-client isn't as expected, " + problem);
            library.display = nullptr;
            return false;
        }
        // the game's objects call into vkPost from now on: it must not be unloaded (when the game ends Vulkan, for one)
        stayLoaded();
        return true;
    }

    void waylandHold::detach()
    {
        drop();
        cursorSurface.store(nullptr, std::memory_order_relaxed);
        locked.store(false, std::memory_order_relaxed);
        library = Library();
    }

    int waylandHold::update(const std::vector<wl_proxy*>& own)
    {
        if (!library.display)
            return 0;
        int  count    = 0;
        bool isLocked = false;
        const std::vector<uintptr_t> objects = readObjects(library.mapWord);
        for (size_t id = 2; id < objects.size(); id++)
        {
            wl_proxy* proxy = reinterpret_cast<wl_proxy*>(objects[id]);
            if (!proxy || std::find(own.begin(), own.end(), proxy) != own.end())
                continue;
            uintptr_t words[proxyWords] = {};
            if (!readObject(proxy, words) || uint32_t(words[idWord]) != id
                || words[displayWord] != reinterpret_cast<uintptr_t>(library.display))
                continue;
            const Kind kind = kindOf(reinterpret_cast<const void*>(words[interfaceWord]));
            uint64_t mark = 0;
            if (kind == Kind::LockedPointer)
                isLocked = true;
            else if (kind != Kind::Other && readMemory(reinterpret_cast<const void*>(words[library.userDataWord]), &mark, sizeof(mark)) && mark == heldMagic)
                continue;
            else if (kind != Kind::Other)
                count += hold(proxy, words, kind);
        }
        locked.store(isLocked, std::memory_order_relaxed);
        return count;
    }

    void waylandHold::begin(const std::vector<uint32_t>& keyCodes, uint32_t serial)
    {
        menuCodes.clearAll();
        for (uint32_t code : keyCodes)
            menuCodes.set(code);
        if (holding.load(std::memory_order_relaxed))
            return;
        motionX.store(0, std::memory_order_relaxed);
        motionY.store(0, std::memory_order_relaxed);
        motionFrom.store(nullptr, std::memory_order_relaxed);
        beginSerial.store(serial, std::memory_order_relaxed);
        beginKnown.store(serial != 0, std::memory_order_relaxed);
        holding.store(true, std::memory_order_release);
    }

    void waylandHold::end(uint32_t serial)
    {
        if (holding.load(std::memory_order_relaxed) && serial != 0)
        {
            // (opened before there was any event, by a controller or in a new window: everything up to now was the menu's)
            const uint32_t after = beginKnown.load(std::memory_order_relaxed) ? beginSerial.load(std::memory_order_relaxed) : serial - 0x40000000u;
            // (each number is changed while its span isn't used)
            const bool known = spans[0].known.load(std::memory_order_relaxed);
            spans[1].known.store(false, std::memory_order_release);
            spans[1].after.store(spans[0].after.load(std::memory_order_relaxed), std::memory_order_relaxed);
            spans[1].last.store(spans[0].last.load(std::memory_order_relaxed), std::memory_order_relaxed);
            spans[1].known.store(known, std::memory_order_release);
            spans[0].known.store(false, std::memory_order_release);
            spans[0].after.store(after, std::memory_order_relaxed);
            spans[0].last.store(serial, std::memory_order_relaxed);
            spans[0].known.store(true, std::memory_order_release);
        }
        holding.store(false, std::memory_order_release);
    }

    bool waylandHold::active()
    {
        return holding.load(std::memory_order_acquire);
    }

    void waylandHold::drop()
    {
        for (Span& span : spans)
            span.known.store(false, std::memory_order_release);
        holding.store(false, std::memory_order_release);
    }

    bool waylandHold::pointerLocked()
    {
        return locked.load(std::memory_order_relaxed);
    }

    void waylandHold::takeMotion(double& x, double& y)
    {
        x = double(motionX.exchange(0, std::memory_order_relaxed)) / 256.0;
        y = double(motionY.exchange(0, std::memory_order_relaxed)) / 256.0;
    }

    void waylandHold::restoreCursor(uint32_t enterSerial, wl_surface* surface, int32_t x, int32_t y)
    {
        cursorSerial.store(enterSerial, std::memory_order_relaxed);
        cursorSurface.store(surface, std::memory_order_relaxed);
        cursorX.store(x, std::memory_order_relaxed);
        cursorY.store(y, std::memory_order_relaxed);
        cursorWanted.fetch_add(1, std::memory_order_release);
    }
} // namespace vkPost
