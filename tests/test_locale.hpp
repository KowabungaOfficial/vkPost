#pragma once

// VKPOST_TEST_LOCALE=tr_TR.UTF-8: the test program uses this language, as games and Wine do with the system's. Numbers get a comma
// in German, and in Turkish "i" and "I" aren't the same letter.
#include <clocale>
#include <cstdlib>
#include <iostream>
#include <locale>

namespace
{
    [[maybe_unused]] const bool testLocaleSet = [] {
        const char* name = std::getenv("VKPOST_TEST_LOCALE");
        if (!name || !*name)
            return false;
        if (!std::setlocale(LC_ALL, name))
        {
            std::cerr << "VKPOST_TEST_LOCALE: " << name << " isn't installed" << std::endl;
            std::exit(77); // (Meson: skipped)
        }
        std::locale::global(std::locale(name));
        return true;
    }();
}
