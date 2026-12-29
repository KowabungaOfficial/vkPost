#pragma once

#include <string>
#include <vector>

namespace vkPost
{
    // The language of the settings menu and the on-screen messages (Vulkan and OpenGL): `language` in the config, "auto"
    // (the default) takes it from LC_ALL, LC_MESSAGES or LANG. English (en), Spanish (es), Portuguese (pt), French (fr),
    // German (de) and Italian (it); others are English. The log stays readable for bug reports in any of them: errors
    // of effects and file names are never translated.
    void setLanguage(const std::string& setting);
    // the code of the language in use ("en", "es", ...)
    std::string language();
    // the languages there are, "en" first
    const std::vector<std::string>& languages();

    // the text in the language in use, %1 to %9 replaced by args; English (with the args) if there is no translation
    std::string tr(const std::string& english, const std::vector<std::string>& args = {});

    // every text with its translations in the order of languages() after "en" (for tests)
    std::vector<std::pair<std::string, std::vector<std::string>>> allTranslations();

    // UTF-8 text: its length in characters, cut or padded with spaces to a length, and wrapped into lines of at most
    // columns characters (at spaces)
    size_t                   textLength(const std::string& text);
    std::string              fitText(const std::string& text, size_t length);
    std::vector<std::string> wrapText(const std::string& text, size_t columns);
} // namespace vkPost
