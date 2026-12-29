// SPDX-License-Identifier: AGPL-3.0-only
// Opt-in development precompiled header. Include only stable JUCE headers that
// do not depend on per-translation-unit plugin-host macros (JUCE_PLUGINHOST_*).
// JUCE_PLUGINHOST_VST3/LV2 remain set by Processor.cpp and
// ProcessorHostedEffects.cpp before juce_audio_processors is included, so the
// PCH cannot change those compile-time definitions.
#pragma once
#include <juce_gui_extra/juce_gui_extra.h>
