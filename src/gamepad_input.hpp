#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct input_event;

namespace vkPost
{
    // A controller button or a combination such as "Back+RB", by the names of an Xbox controller: A, B, X, Y, LB, RB,
    // LT, RT, Back (Select, View, Share), Start (Menu, Options), Guide (Home, PS, Steam), LS and RS (the sticks pressed,
    // also L3, R3), DpadUp, DpadDown, DpadLeft, DpadRight. PlayStation names work too: Cross, Circle, Square, Triangle,
    // L1, R1, L2, R2.
    struct GamepadBinding
    {
        std::string           name;
        std::vector<uint16_t> buttons; // Linux input codes (BTN_*), the D-pad and triggers also as buttons

        bool valid() const
        {
            return !buttons.empty();
        }
        // whether the other one has all of its buttons and more: RB of Back+RB
        bool isPartOf(const GamepadBinding& other) const;
    };

    GamepadBinding parseGamepadBinding(const std::string& text);
    // whether all of its buttons are ones that there are (parseGamepadBinding says so in the log if not)
    bool isGamepadBinding(const std::string& text);

    // The controllers of the computer, read through their input devices (/dev/input/event*, which the logged in user
    // can read on most distributions). Devices are found again every two seconds, so controllers can be plugged in while
    // the game runs. Nothing is opened before enable().
    class GamepadState
    {
    public:
        GamepadState() = default;
        ~GamepadState();
        GamepadState(const GamepadState&)            = delete;
        GamepadState& operator=(const GamepadState&) = delete;

        // start (or stop) reading the controllers
        void enable(bool on);
        bool enabled() const
        {
            return active;
        }

        // reads the events since the last call; once per frame
        void update();
        // Whether the controllers are only for vkPost (the menu is open). Taken from the game, and given back, when no
        // button is down and the sticks are in the middle: the game would otherwise think that they still are.
        void exclusive(bool on)
        {
            wantExclusive = on;
        }
        // gives them back at once, also after a crash (no locks, no memory)
        static void dropExclusive();
        // all buttons of the binding held on one controller
        bool isPressed(const GamepadBinding& binding) const;

        // an event of a device (for update(), and for tests without devices)
        void processEvent(int device, const input_event& event);
        // a device for tests: its events come through processEvent(device, ...)
        int addTestDevice();

    private:
        struct Device
        {
            int                   fd = -1;
            std::string           path;
            std::vector<uint16_t> held;                       // the buttons that are down
            int                   triggerMax[2] = {255, 255}; // ABS_Z, ABS_RZ ranges, for the analog triggers
            int                   hat[2]        = {0, 0};     // ABS_HAT0X, ABS_HAT0Y
            bool                  exclusive     = false;
        };

        bool                     active        = false;
        bool                     wantExclusive = false;
        std::vector<Device>      devices;
        std::vector<std::string> notGamepads; // devices that were looked at and aren't controllers
        uint64_t                 lastScanNs = 0;

        void scan();
        void close(Device& device);
        void setButton(Device& device, uint16_t code, bool down);
        void resync(Device& device);
        void updateExclusive(Device& device);
    };
} // namespace vkPost
