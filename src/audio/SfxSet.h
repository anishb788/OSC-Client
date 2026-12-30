// SPDX-License-Identifier: GPL-3.0-or-later
// M5 H15c: what each UI sound is made of: the set the user picked from the H15b candidates. audio::init renders these once at start. at the levels
// the user chose on the TV. All are our own synthesis. Pure.
#pragma once
#include "audio/Audio.h"
#include "audio/Synth.h"

namespace audio::sfxset {
synth::Patch patch(Sfx s); // the sound the app plays
} // namespace audio::sfxset
