#!/usr/bin/env python3
# T3K MinGW cross-compile patches for the JUCE headers/sources under libs/juce
# (a gitignored checkout). These are the MinGW-w64-only gaps that make JUCE's
# Windows code fail to compile under a system MinGW cross-compile (glibc pulls
# the missing bits in transitively, so they never surface on a native Linux
# build). CMake invokes this at configure time when targeting Windows + MinGW;
# it is idempotent - each patch is guarded by a T3K_MINGW_* marker (or an
# equivalent #define) and is skipped when already applied.
#
# Every target file is CRLF; we match in an LF-normalised copy and write back
# as CRLF so the line endings stay consistent with the rest of the file.

import sys
from pathlib import Path

# (relative path, idempotency marker, anchor, replacement)
PATCHES = [
    (
        "modules/juce_gui_basics/native/accessibility/juce_UIATextProvider_windows.h",
        "T3K_MINGW_CARET",
        "namespace juce\n{\n",
        (
            "namespace juce\n{\n"
            "\n"
            "// T3K_MINGW_CARET: this JUCE build's UIA text provider references the\n"
            "// CaretPosition enum, which is not defined elsewhere in this JUCE tree (a\n"
            "// Windows-only include-order gap). Define it here so the header compiles.\n"
            "enum CaretPosition\n"
            "{\n"
            "    CaretPosition_Unknown         = 0,\n"
            "    CaretPosition_BeginningOfLine = 1,\n"
            "    CaretPosition_EndOfLine       = 2\n"
            "};\n"
        ),
    ),
    (
        "modules/juce_audio_devices/native/juce_Midi_windows.cpp",
        "#define __callback",
        "private:\n            static __callback DWORD CALLBACK callback",
        (
            "private:\n"
            "#ifndef __callback\n"
            "#define __callback\n"
            "#endif\n"
            "            static __callback DWORD CALLBACK callback"
        ),
    ),
    (
        "modules/juce_core/native/juce_SystemStats_windows.cpp",
        "T3K_MINGW_CPUID",
        "#else\n"
        "static void callCPUID (int result[4], int infoType)\n"
        "{\n"
        "    __cpuid (result, infoType);\n"
        "}\n"
        " #endif",
        "#else\n"
        "#include <cpuid.h>  // T3K_MINGW_CPUID: MinGW's __cpuid intrinsic lives in <cpuid.h>\n"
        "static void callCPUID (int result[4], int infoType)\n"
        "{\n"
        "    unsigned int eax, ebx, ecx, edx;\n"
        "    __cpuid (infoType, eax, ebx, ecx, edx);  // T3K_MINGW_CPUID: MinGW macro = (leaf, eax, ebx, ecx, edx)\n"
        "    result[0] = (int) eax; result[1] = (int) ebx; result[2] = (int) ecx; result[3] = (int) edx;\n"
        "}\n"
        " #endif",
    ),
    (
        "modules/juce_audio_formats/codecs/juce_WindowsMediaAudioFormat.cpp",
        "T3K_MINGW_MEDIA",
        "                else if (hr == NS_E_NO_MORE_SAMPLES)",
        (
            "#ifndef NS_E_NO_MORE_SAMPLES\n"
            "#define NS_E_NO_MORE_SAMPLES 0x889003F1  // T3K_MINGW_MEDIA: not in this MinGW's media headers\n"
            "#endif\n"
            "                else if (hr == NS_E_NO_MORE_SAMPLES)"
        ),
    ),
    (
        "modules/juce_graphics/native/juce_Direct2DImage_windows.cpp",
        "T3K_MINGW_D2D",
        "        effect->SetInput (0, input);\n",
        (
            "        effect->SetInput (0, input);\n"
            "#ifndef D2D1_SATURATION_PROP_SATURATION\n"
            "#define D2D1_SATURATION_PROP_SATURATION 0  // T3K_MINGW_D2D: not in this MinGW's d2d1effects enums (other single-prop effects are 0)\n"
            "#endif\n"
        ),
    ),
    (
        # The VST3 manifest helper (a separate CMake sub-build) calls CoCreateGuid,
        # which MinGW does not auto-link; without the Windows COM libs the VST3
        # cross-compile dies at the tool's link step with `undefined reference to
        # __imp_CoCreateGuid`. The Standalone .exe does not build this tool, so it
        # is unaffected. Patched here (not hand-edited) because this file is
        # CRLF-normalised by this script on every configure.
        "extras/Build/CMake/juce_vst3_helper/CMakeLists.txt",
        "T3K_MINGW_VST3HELPER_UUID",
        "if(CMAKE_SYSTEM_NAME STREQUAL \"Darwin\")\n"
        "    target_link_libraries(${helper_name} PRIVATE \"-framework Foundation\")\n"
        "endif()",
        (
            "if(CMAKE_SYSTEM_NAME STREQUAL \"Darwin\")\n"
            "    target_link_libraries(${helper_name} PRIVATE \"-framework Foundation\")\n"
            "endif()\n"
            "\n"
            "# T3K_MINGW_VST3HELPER_UUID: CoCreateGuid (uuid.dll) is not auto-linked by\n"
            "# MinGW; the VST3 manifest helper needs the Windows COM libs to link.\n"
            "if(CMAKE_SYSTEM_NAME STREQUAL \"Windows\" AND MINGW)\n"
            "    target_link_libraries(${helper_name} PRIVATE -luuid -lole32)\n"
            "endif()"
        ),
    ),
]


def main() -> int:
    root = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(".")
    juce = root / "libs" / "juce"
    if not juce.is_dir():
        print(f"mingw-patch: {juce} not found; nothing to do", file=sys.stderr)
        return 0

    applied = 0
    for rel, marker, anchor, replacement in PATCHES:
        path = juce / rel
        if not path.exists():
            print(f"mingw-patch: skip (missing) {rel}")
            continue
        text = path.read_bytes().decode("utf-8")
        lf = text.replace("\r\n", "\n")
        if marker in lf:
            continue  # already applied
        if anchor not in lf:
            print(
                f"mingw-patch: ERROR - anchor not found in {rel}; the JUCE source "
                "layout likely changed. Update the anchor in script/mingw-patch.py.",
                file=sys.stderr,
            )
            return 1
        lf = lf.replace(anchor, replacement, 1)
        if marker not in lf:
            print(f"mingw-patch: ERROR - marker {marker!r} missing after patching {rel}", file=sys.stderr)
            return 1
        path.write_bytes(lf.replace("\n", "\r\n").encode("utf-8"))
        applied += 1
        print(f"mingw-patch: patched {rel}")

    print(f"mingw-patch: {applied} applied, {len(PATCHES) - applied} already present")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
