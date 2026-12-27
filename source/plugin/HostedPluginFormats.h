// SPDX-License-Identifier: AGPL-3.0-only
// Self-contained JUCE VST3/LV2 host format implementations for the existing
// plugin target. The protected CMake source/define list is unchanged, so this
// translation unit compiles the pinned JUCE format implementations with the
// hosting flags enabled before the first JUCE header include (see Processor.cpp).
#pragma once
#if !defined(JUCE_PLUGINHOST_VST3) || !JUCE_PLUGINHOST_VST3 || !defined(JUCE_PLUGINHOST_LV2) || !JUCE_PLUGINHOST_LV2
#error "HostedPluginFormats requires JUCE_PLUGINHOST_VST3 and JUCE_PLUGINHOST_LV2 before JUCE headers"
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
// VST3 SDK headers define UNICODE before including windows.h on Windows, so
// compile that implementation first.
#include <juce_audio_processors_headless/format_types/juce_VST3PluginFormatHeadless.cpp>
#if JUCE_WINDOWS
// The bundled LV2 C libraries use the ANSI Windows APIs. windows.h was already
// included above with UNICODE defined, so bind their calls explicitly to the A
// entry points instead of the Unicode aliases.
#undef GetTempPath
#define GetTempPath GetTempPathA
#undef GetFullPathName
#define GetFullPathName GetFullPathNameA
#undef CreateHardLink
#define CreateHardLink CreateHardLinkA
#undef FindFirstFile
#define FindFirstFile FindFirstFileA
#undef FindNextFile
#define FindNextFile FindNextFileA
#undef WIN32_FIND_DATA
#define WIN32_FIND_DATA WIN32_FIND_DATAA
#undef RemoveDirectory
#define RemoveDirectory RemoveDirectoryA
#undef ExpandEnvironmentStrings
#define ExpandEnvironmentStrings ExpandEnvironmentStringsA
#undef LoadLibrary
#define LoadLibrary LoadLibraryA
#endif
#include <juce_audio_processors_headless/format_types/juce_LV2SupportLibs.cpp>
#include <juce_audio_processors_headless/format_types/juce_LV2PluginFormatHeadless.cpp>
