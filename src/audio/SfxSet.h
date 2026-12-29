// SPDX-License-Identifier: GPL-3.0-or-later
// M5 H15a: what each UI sound is made of. audio::init renders these once at start. The sounds offered to replace them (M5 H15b, DEBUGTOOLS builds
// only) are in audio/SfxCandidates.h. Pure.
#pragma once
#include "audio/Audio.h"
#include "audio/Synth.h"

namespace audio::sfxset {
synth::Patch patch(Sfx s); // the sound the app plays
} // namespace audio::sfxset
