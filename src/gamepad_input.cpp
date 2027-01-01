#include "gamepad_input.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <sstream>

#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "logger.hpp"
#include "number_text.hpp"

namespace vkPost
{
    namespace
    {
        uint64_t nowNs()
        {
            timespec now;
            clock_gettime(CLOCK_MONOTONIC, &now);
            return uint64_t(now.tv_sec) * 1000000000ull + uint64_t(now.tv_nsec);
        }

        std::string lower(std::string text)
        {
            text = lowerCase(text);
            return text;
        }

        // the codes of the Linux gamepad drivers (xpad and Steam's virtual controller, hid-playstation, hid-nintendo):
        // A and B are the bottom and right buttons, X and Y the left and top ones of xpad (BTN_X and BTN_Y)
        int buttonCode(const std::string& name)
        {
            static const std::pair<const char*, int> names[] = {
                {"a", BTN_A},
                {"cross", BTN_A},
                {"south", BTN_SOUTH},
                {"b", BTN_B},
                {"circle", BTN_B},
                {"east", BTN_EAST},
                {"x", BTN_X},
                {"square", BTN_Y},
                {"y", BTN_Y},
                {"triangle", BTN_X},
                {"north", BTN_NORTH},
                {"west", BTN_WEST},
                {"lb", BTN_TL},
                {"l1", BTN_TL},
                {"rb", BTN_TR},
                {"r1", BTN_TR},
                {"lt", BTN_TL2},
                {"l2", BTN_TL2},
                {"rt", BTN_TR2},
                {"r2", BTN_TR2},
                {"back", BTN_SELECT},
                {"select", BTN_SELECT},
                {"view", BTN_SELECT},
                {"share", BTN_SELECT},
                {"start", BTN_START},
                {"menu", BTN_START},
                {"options", BTN_START},
                {"guide", BTN_MODE},
                {"home", BTN_MODE},
                {"ps", BTN_MODE},
                {"steam", BTN_MODE},
                {"mode", BTN_MODE},
                {"ls", BTN_THUMBL},
                {"l3", BTN_THUMBL},
                {"rs", BTN_THUMBR},
                {"r3", BTN_THUMBR},
                {"dpadup", BTN_DPAD_UP},
                {"dpaddown", BTN_DPAD_DOWN},
                {"dpadleft", BTN_DPAD_LEFT},
                {"dpadright", BTN_DPAD_RIGHT},
                {"up", BTN_DPAD_UP},
                {"down", BTN_DPAD_DOWN},
                {"left", BTN_DPAD_LEFT},
                {"right", BTN_DPAD_RIGHT},
            };
            const std::string key = lower(name);
            for (const auto& [n, code] : names)
                if (key == n)
                    return code;
            return -1;
        }

        // the controllers that are only for vkPost now, for dropExclusive()
        std::atomic<int> exclusiveFds[8] = {-1, -1, -1, -1, -1, -1, -1, -1};

        bool testBit(const unsigned long* bits, int bit)
        {
            const int perLong = int(sizeof(unsigned long) * 8);
            return (bits[bit / perLong] >> (bit % perLong)) & 1;
        }
    } // namespace

    bool isGamepadBinding(const std::string& text)
    {
        std::stringstream stream(text);
        std::string       part;
        bool              any = false;
        while (std::getline(stream, part, '+'))
        {
            part.erase(0, part.find_first_not_of(" \t"));
            part.erase(part.find_last_not_of(" \t") + 1);
            if (part.empty())
                continue;
            if (buttonCode(part) < 0)
                return false;
            any = true;
        }
        return any;
    }

    GamepadBinding parseGamepadBinding(const std::string& text)
    {
        GamepadBinding binding;
        binding.name = text;
        std::stringstream stream(text);
        std::string       part;
        while (std::getline(stream, part, '+'))
        {
            part.erase(0, part.find_first_not_of(" \t"));
            part.erase(part.find_last_not_of(" \t") + 1);
            if (part.empty())
                continue;
            const int code = buttonCode(part);
            if (code < 0)
            {
                Logger::warn("unknown controller button \"" + part + "\" in \"" + text
                             + "\" (A, B, X, Y, LB, RB, LT, RT, Back, Start, Guide, LS, RS, DpadUp, DpadDown, DpadLeft, DpadRight)");
                return GamepadBinding{text, {}};
            }
            binding.buttons.push_back(uint16_t(code));
        }
        return binding;
    }

    bool GamepadBinding::isPartOf(const GamepadBinding& other) const
    {
        return valid() && other.buttons.size() > buttons.size()
               && std::all_of(buttons.begin(), buttons.end(), [&](uint16_t button) { return std::find(other.buttons.begin(), other.buttons.end(), button) != other.buttons.end(); });
    }

    GamepadState::~GamepadState()
    {
        enable(false);
    }

    void GamepadState::enable(bool on)
    {
        if (on == active)
            return;
        active = on;
        if (!on)
        {
            for (auto& device : devices)
                close(device);
            devices.clear();
            notGamepads.clear();
            lastScanNs = 0;
        }
    }

    void GamepadState::dropExclusive()
    {
        for (auto& slot : exclusiveFds)
        {
            const int fd = slot.exchange(-1);
            if (fd >= 0)
                ioctl(fd, EVIOCGRAB, nullptr);
        }
    }

    void GamepadState::updateExclusive(Device& device)
    {
        if (device.fd < 0 || device.exclusive == wantExclusive || !device.held.empty())
            return;
        if (wantExclusive)
        {
            for (int axis : {ABS_X, ABS_Y, ABS_RX, ABS_RY})
            {
                input_absinfo info = {};
                if (ioctl(device.fd, EVIOCGABS(axis), &info) >= 0 && info.maximum > info.minimum
                    && std::abs(2 * int64_t(info.value) - info.maximum - info.minimum) * 4 > int64_t(info.maximum) - info.minimum)
                    return; // the stick is a quarter of the way out or more
            }
            for (auto& slot : exclusiveFds)
            {
                int none = -1;
                if (!slot.compare_exchange_strong(none, device.fd))
                    continue;
                device.exclusive = ioctl(device.fd, EVIOCGRAB, 1) >= 0;
                if (!device.exclusive)
                    slot.store(-1); // another program has it for itself
                return;
            }
            return;
        }
        for (auto& slot : exclusiveFds)
        {
            int fd = device.fd;
            if (slot.compare_exchange_strong(fd, -1))
                ioctl(device.fd, EVIOCGRAB, nullptr);
        }
        device.exclusive = false;
    }

    void GamepadState::close(Device& device)
    {
        for (auto& slot : exclusiveFds)
        {
            int fd = device.fd;
            if (device.fd >= 0)
                slot.compare_exchange_strong(fd, -1);
        }
        device.exclusive = false;
        if (device.fd >= 0)
            ::close(device.fd);
        device.fd = -1;
        device.held.clear();
    }

    void GamepadState::scan()
    {
        std::error_code ignored;
        for (const auto& entry : std::filesystem::directory_iterator("/dev/input", ignored))
        {
            const std::string path = entry.path().string();
            if (entry.path().filename().string().rfind("event", 0) != 0)
                continue;
            if (std::any_of(devices.begin(), devices.end(), [&](const Device& d) { return d.path == path; })
                || std::find(notGamepads.begin(), notGamepads.end(), path) != notGamepads.end())
                continue;
            const int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
            if (fd < 0)
            {
                // no access: not looked at again (the permissions of a device don't change while it's there)
                notGamepads.push_back(path);
                continue;
            }
            unsigned long keys[(KEY_MAX + 1) / (sizeof(unsigned long) * 8) + 1] = {};
            const bool    readable                                              = ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) >= 0;
            if (!readable || !(testBit(keys, BTN_GAMEPAD) || testBit(keys, BTN_SOUTH)))
            {
                ::close(fd);
                notGamepads.push_back(path);
                continue;
            }
            Device device;
            device.fd   = fd;
            device.path = path;
            for (int axis : {ABS_Z, ABS_RZ})
            {
                input_absinfo info = {};
                if (ioctl(fd, EVIOCGABS(axis), &info) >= 0 && info.maximum > 0)
                    device.triggerMax[axis == ABS_Z ? 0 : 1] = info.maximum;
            }
            char name[128] = {};
            ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
            Logger::info(std::string("controller: ") + name + " (" + path + ")");
            devices.push_back(std::move(device));
            resync(devices.back());
        }
    }

    // the buttons that are down now, after events were lost (SYN_DROPPED) or when the device is new
    void GamepadState::resync(Device& device)
    {
        if (device.fd < 0)
            return;
        unsigned long keys[(KEY_MAX + 1) / (sizeof(unsigned long) * 8) + 1] = {};
        if (ioctl(device.fd, EVIOCGKEY(sizeof(keys)), keys) < 0)
            return;
        device.held.clear();
        for (int code = BTN_MISC; code <= BTN_DPAD_RIGHT; code++)
            if (testBit(keys, code))
                device.held.push_back(uint16_t(code));
    }

    void GamepadState::setButton(Device& device, uint16_t code, bool down)
    {
        auto it = std::find(device.held.begin(), device.held.end(), code);
        if (down && it == device.held.end())
            device.held.push_back(code);
        else if (!down && it != device.held.end())
            device.held.erase(it);
    }

    void GamepadState::processEvent(int index, const input_event& event)
    {
        if (index < 0 || size_t(index) >= devices.size())
            return;
        Device& device = devices[size_t(index)];
        if (event.type == EV_KEY)
            setButton(device, event.code, event.value != 0);
        else if (event.type == EV_ABS)
        {
            switch (event.code)
            {
                // the D-pad of most controllers is a hat: -1, 0, 1
                case ABS_HAT0X:
                    setButton(device, BTN_DPAD_LEFT, event.value < 0);
                    setButton(device, BTN_DPAD_RIGHT, event.value > 0);
                    break;
                case ABS_HAT0Y:
                    setButton(device, BTN_DPAD_UP, event.value < 0);
                    setButton(device, BTN_DPAD_DOWN, event.value > 0);
                    break;
                // analog triggers: pressed beyond half way
                case ABS_Z: setButton(device, BTN_TL2 | 0x8000, event.value * 2 > device.triggerMax[0]); break;
                case ABS_RZ: setButton(device, BTN_TR2 | 0x8000, event.value * 2 > device.triggerMax[1]); break;
                default: break;
            }
        }
        else if (event.type == EV_SYN && event.code == SYN_DROPPED)
            resync(device);
    }

    int GamepadState::addTestDevice()
    {
        devices.push_back(Device{});
        devices.back().path = "test";
        return int(devices.size() - 1);
    }

    void GamepadState::update()
    {
        if (!active)
            return;
        const uint64_t now = nowNs();
        if (lastScanNs == 0 || now - lastScanNs > 2000000000ull)
        {
            lastScanNs = now;
            scan();
        }
        for (size_t i = 0; i < devices.size(); i++)
        {
            Device& device = devices[i];
            if (device.fd < 0)
                continue;
            input_event events[64];
            while (true)
            {
                const ssize_t got = ::read(device.fd, events, sizeof(events));
                if (got <= 0)
                {
                    if (got < 0 && errno != EAGAIN && errno != EINTR)
                    {
                        // unplugged
                        Logger::info("controller gone: " + device.path);
                        close(device);
                    }
                    break;
                }
                for (size_t e = 0; e < size_t(got) / sizeof(input_event); e++)
                    processEvent(int(i), events[e]);
            }
            updateExclusive(device);
        }
        // devices that are gone are forgotten, so that they are found again when plugged in
        devices.erase(std::remove_if(devices.begin(), devices.end(), [](const Device& d) { return d.fd < 0 && d.path != "test"; }), devices.end());
    }

    bool GamepadState::isPressed(const GamepadBinding& binding) const
    {
        if (!binding.valid())
            return false;
        for (const auto& device : devices)
        {
            bool all = true;
            for (uint16_t button : binding.buttons)
            {
                // a trigger is pressed as a button (digital triggers) or beyond half way (analog ones)
                const bool down = std::find(device.held.begin(), device.held.end(), button) != device.held.end()
                                  || ((button == BTN_TL2 || button == BTN_TR2)
                                      && std::find(device.held.begin(), device.held.end(), uint16_t(button | 0x8000)) != device.held.end());
                if (!down)
                {
                    all = false;
                    break;
                }
            }
            if (all)
                return true;
        }
        return false;
    }
} // namespace vkPost
