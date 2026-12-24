// libFuzzer harness for the ReShade FX compiler in src/reshade (preprocessor, parser, SPIR-V code generation for Vulkan
// and GLSL code generation for OpenGL), with the options vkPost uses. Built without asserts like vkPost builds the compiler.
//   clang++ -g -O1 -std=c++20 -DNDEBUG -fsanitize=fuzzer,address,undefined -Isrc/reshade tests/fuzz/fuzz_reshade.cpp \
//       src/reshade/effect_*.cpp -o fuzz_reshade
//   mkdir -p corpus && cp /path/to/reshade-shaders/Shaders/*.fx corpus/ && ./fuzz_reshade -max_len=65536 -timeout=10 corpus
// Found in ReShade 6.9.1 and fixed in src/reshade (see src/reshade/VERSION): a null pointer write for code outside of
// functions, two endless loops for an unterminated string in a macro argument, #include of a directory and a read past
// the end of a macro with a NUL character.
#include "effect_codegen.hpp"
#include "effect_parser.hpp"
#include "effect_preprocessor.hpp"

#include <cstdint>
#include <initializer_list>
#include <string>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    reshadefx::preprocessor preprocessor;
    preprocessor.add_macro_definition("__RESHADE__", "2147483647");
    preprocessor.add_macro_definition("BUFFER_WIDTH", "640");
    preprocessor.add_macro_definition("BUFFER_HEIGHT", "480");
    preprocessor.add_macro_definition("BUFFER_RCP_WIDTH", "(1.0 / BUFFER_WIDTH)");
    preprocessor.add_macro_definition("BUFFER_RCP_HEIGHT", "(1.0 / BUFFER_HEIGHT)");
    if (!preprocessor.append_string(std::string(reinterpret_cast<const char*>(data), size), "fuzz.fx"))
    {
        return 0;
    }

    reshadefx::parser parser;
    parser.set_codegen_spirv(true, true, true, false, true);
    if (parser.parse(preprocessor.output()) && parser.output())
    {
        (void) parser.output()->finalize_code();
    }

    // the OpenGL version: one piece of code per entry point of each pass, for desktop OpenGL and for OpenGL ES (1D
    // textures as 2D ones)
    for (bool es : {false, true})
    {
        reshadefx::parser glslParser;
        glslParser.set_codegen_glsl(false, false, true, false, true, es);
        if (glslParser.parse(preprocessor.output()) && glslParser.output())
        {
            const reshadefx::codegen* codegen = glslParser.output();
            for (const auto& technique : codegen->module().techniques)
            {
                for (const auto& pass : technique.passes)
                {
                    std::string code, assembly, errors;
                    for (const std::string* entryPoint : {&pass.vs_entry_point, &pass.ps_entry_point, &pass.cs_entry_point})
                    {
                        if (!entryPoint->empty())
                            (void) codegen->assemble_code_for_entry_point(*entryPoint, code, assembly, errors);
                    }
                }
            }
        }
    }
    return 0;
}
