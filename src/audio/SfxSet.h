// SPDX-License-Identifier: GPL-3.0-or-later
// M5 H15a: what each UI sound is made of. audio::init renders these once at start; the DEBUGTOOLS sound-test screen (`--screen sfxtest`) plays every
// candidate. A sound has one candidate for now: today's (H15b adds more, H15c keeps the picked ones). Pure.
#pragma once
#include "audio/Audio.h"
#include "audio/Synth.h"

namespace audio::sfxset {
int candidates(Sfx s); // at least 1
synth::Patch patch(Sfx s, int candidate = 0); // candidate 0 is the one the app plays; out of range gives it too
} // namespace audio::sfxset
