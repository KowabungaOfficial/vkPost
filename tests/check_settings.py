#!/usr/bin/env python3
# Every setting that the code reads is one of the list that mistakes are found with (src/setting_check.cpp, src/settings.cpp),
# is in config/vkPost.conf and in the README, and the defaults that the config file names are the ones of the code. The config
# file itself, also with everything in it that is commented out, has no mistakes.
#
# usage: tests/check_settings.py <build-dir>     (a build with -Dtests=true)

import glob
import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# only while the menu is open, never in a file
MENU_ONLY = {"hdrCalibration"}


def read(path):
    with open(os.path.join(ROOT, path), encoding="utf-8") as file:
        return file.read()


def main():
    tests = os.path.join(os.path.abspath(sys.argv[1]), "tests/vkpost-unit-tests")

    def run(*arguments):
        return subprocess.run([tests, *arguments], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, check=True, text=True).stdout.splitlines()
    names = set(line for line in run("--setting-names") if line)
    problems = []

    code = set()
    for folder in ("src/*.cpp", "src/*.hpp", "src/gl/*.cpp", "src/gl/*.hpp"):
        for file in glob.glob(os.path.join(ROOT, folder)):
            if os.path.basename(file) in ("setting_check.cpp", "settings.cpp"):
                continue
            text = read(os.path.relpath(file, ROOT))
            code |= set(re.findall(r'(?:getOption<[^(;]*>|hasOption|findOverride|findConfiguredOption|button)\(\s*"([A-Za-z0-9]+)"', text))
            code |= set(re.findall(r'for \(const auto& \[option, macro\][^;]*?"([a-zA-Z]+)"', text))
    shaders = "".join(read(os.path.relpath(f, ROOT)) for f in glob.glob(os.path.join(ROOT, "src/shader/fx/*.fx")))
    problems += ["the code reads %s, which isn't in the list of settings" % name for name in sorted(code - names)]
    everything = shaders + read("src/vkpost.in") + "".join(read(os.path.relpath(f, ROOT)) for f in glob.glob(os.path.join(ROOT, "src/**/*.cpp"), recursive=True)
                                                           if os.path.basename(f) not in ("setting_check.cpp", "settings.cpp", "translations.cpp"))
    problems += ["nothing reads the setting %s" % name for name in sorted(names - code) if not re.search(r"\b%s\b" % name, everything)]

    config = read("config/vkPost.conf")
    documented = set(re.findall(r"^#?\s*([A-Za-z0-9]+) = ", config, re.M))
    problems += ["config/vkPost.conf doesn't have %s" % name for name in sorted(names - documented - MENU_ONLY)]
    readme = read("README.md")
    problems += ["the README doesn't have %s" % name for name in sorted(names) if not re.search(r"\b%s\b" % name, readme)]

    # the defaults that the comments above a setting name
    defaults = {}
    for line in run("--options"):
        fields = line.split("\t")
        if len(fields) >= 10:
            defaults[fields[1]] = fields[4]
    comments = []
    for line in config.splitlines():
        setting = re.match(r"^#?([A-Za-z0-9]+) = (.*)$", line)
        if setting and setting.group(1) in names:
            said = re.findall(r"[Dd]efault:? ([^\s,;()]+)", " ".join(comments))
            name = setting.group(1)
            if said and name in defaults:
                value = said[-1].rstrip(".")

                def number(text):
                    try:
                        return float(text)
                    except ValueError:
                        return text.lower()
                if value not in ("hdrScreenPeak", "hdrScreenPaperWhite") and number(value) != number(defaults[name]):
                    problems.append("config/vkPost.conf says the default of %s is %s, it is %s" % (name, value, defaults[name]))
            comments = []
        elif line.startswith("#==") or not line.strip():
            comments = []
        elif line.startswith("#"):
            comments.append(line.lstrip("# "))

    # mistakes in the file, as it is and with everything that's commented out; one setting after the other, as one that is there
    # twice would hide the first
    for what, text in (("config/vkPost.conf", config), ("the examples of config/vkPost.conf", "\n".join(re.findall(r"^#?([A-Za-z0-9.-]+ = .*)$", config, re.M)))):
        seen = {}
        for line in text.splitlines():
            if re.match(r"^[A-Za-z0-9.-]+ = ", line):
                seen.setdefault(line.split(" = ")[0], []).append(line)
        for turn in range(max(len(lines) for lines in seen.values())):
            with tempfile.NamedTemporaryFile("w", suffix=".conf", encoding="utf-8") as file:
                file.write("\n".join(lines[turn] for lines in seen.values() if len(lines) > turn) + "\n")
                file.flush()
                problems += ["%s: %s" % (what, problem) for problem in run("--check", file.name)]

    for problem in problems:
        print("FAIL  " + problem)
    print("%d settings, %d problems" % (len(names), len(problems)))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
