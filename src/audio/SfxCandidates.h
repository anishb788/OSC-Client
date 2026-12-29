// SPDX-License-Identifier: GPL-3.0-or-later
// M5 H15b: the sounds offered to replace today's, for the user to pick from by ear (the DEBUGTOOLS sound-test screen and the WAV files of
// tools/sfx_candidates.cpp). Defined only with OPENSHOP_DEBUGTOOLS: a release build has none of them. All are our own synthesis. Pure.
#pragma once
#include "audio/Audio.h"
#include "audio/Synth.h"

namespace audio::sfxcand {
int count(Sfx s); // today's sound and the new ones
// Candidate 0 is today's (audio/SfxSet.h); 1 .. count - 1 are new, their gain set so that their RMS equals today's sound of the same role
// (synth::loudness). Out of range gives today's.
synth::Patch patch(Sfx s, int candidate);
const char* note(Sfx s, int candidate); // one line: what it aims for
} // namespace audio::sfxcand
