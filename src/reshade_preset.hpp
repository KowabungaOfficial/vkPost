#pragma once

#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace vkPost
{
    // A ReShade preset (ReShadePreset.ini and the like): which techniques are on, in which order, the settings of each
    // effect file and its preprocessor definitions.
    //
    //   Techniques=SMAA@SMAA.fx,LumaSharpen@LumaSharpen.fx    techniques that are on (ReShade 3: names without @file)
    //   TechniqueSorting=LumaSharpen@LumaSharpen.fx,...       the order of all techniques, also those that are off
    //   PreprocessorDefinitions=NAME=VALUE,...                for every effect file
    //   [LumaSharpen.fx]                                      the settings of one effect file
    //   sharp_strength=0.650000
    //   PreprocessorDefinitions=NAME=VALUE,...                for this effect file only (ReShade 5 and newer)
    struct ReshadePreset
    {
        struct Technique
        {
            std::string name; // the technique's name in the .fx file
            std::string file; // the effect file's name as in the preset, e.g. SMAA.fx; empty for ReShade 3 presets
        };

        std::string                                                             path;
        std::vector<Technique>                                                  techniques;      // the ones that are on, in order
        std::vector<std::pair<std::string, std::string>>                        definitions;     // for every effect file
        std::map<std::string, std::map<std::string, std::string>>               settings;        // effect file -> uniform -> value
        std::map<std::string, std::vector<std::pair<std::string, std::string>>> fileDefinitions; // effect file -> ...

        // the value of a setting of an effect file (the section's name is compared without case), if the preset has it
        const std::string* setting(const std::string& file, const std::string& name) const;
        // the definitions of an effect file: the preset's, then the file's own
        std::vector<std::pair<std::string, std::string>> definitionsFor(const std::string& file) const;
    };

    // Parses the text of a preset; never throws, lines it doesn't understand are skipped
    ReshadePreset parseReshadePreset(const std::string& text, const std::string& path = {});

    // Reads a preset file, kept while the file doesn't change; throws std::runtime_error if it can't be read
    std::shared_ptr<const ReshadePreset> loadReshadePreset(const std::string& path);

    // true for a file name ending in .ini (any case): an effect set to such a file is a ReShade preset
    bool isReshadePresetFile(const std::string& path);

    // "NAME=VALUE,NAME2=VALUE2" or "NAME,NAME2" (defined as 1) -> pairs
    std::vector<std::pair<std::string, std::string>> parseReshadeDefinitions(const std::string& text);
} // namespace vkPost
