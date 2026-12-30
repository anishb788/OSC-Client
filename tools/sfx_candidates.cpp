// SPDX-License-Identifier: GPL-3.0-or-later
// M5 H15c: writes the live sounds (audio/SfxSet.h) as 48 kHz mono 16-bit WAV files, <sound>.wav, and a README.txt. Host only:
// `make -f Makefile.pc sfx-candidates` writes them to output/sfx-candidates/.
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "audio/SfxSet.h"

namespace {
void le(std::FILE* f, uint32_t v, int bytes) {
	for (int i = 0; i < bytes; i++) std::fputc((int)((v >> (8 * i)) & 0xff), f);
}

bool writeWav(const std::string& path, const std::vector<int16_t>& pcm) {
	std::FILE* f = std::fopen(path.c_str(), "wb");
	if (!f) return false;
	const uint32_t data = (uint32_t)(pcm.size() * 2);
	std::fputs("RIFF", f);
	le(f, 36 + data, 4);
	std::fputs("WAVEfmt ", f);
	le(f, 16, 4);
	le(f, 1, 2); // PCM
	le(f, 1, 2); // mono
	le(f, synth::kRate, 4);
	le(f, synth::kRate * 2, 4);
	le(f, 2, 2);
	le(f, 16, 2);
	std::fputs("data", f);
	le(f, data, 4);
	for (int16_t v : pcm) le(f, (uint16_t)v, 2);
	const bool written = std::ferror(f) == 0;
	return std::fclose(f) == 0 && written;
}
} // namespace

int main(int argc, char** argv) {
	if (argc != 2) {
		std::fprintf(stderr, "usage: %s <existing folder>\n", argv[0]);
		return 2;
	}
	const std::string dir = argv[1];
	const char* const names[] = {"hover", "select", "back", "page", "error", "home", "key"}; // in the order of audio::Sfx
	static_assert(sizeof names / sizeof names[0] == (size_t)audio::Sfx::Count);
	std::FILE* readme = std::fopen((dir + "/README.txt").c_str(), "wb");
	if (!readme) {
		std::fprintf(stderr, "can't write in %s\n", dir.c_str());
		return 1;
	}
	std::fputs("OpenShop sounds (M5 H15c): what the app plays, at the levels the user chose on the TV.\n\n", readme);
	size_t total = 0;
	for (int i = 0; i < (int)audio::Sfx::Count; i++) {
		const std::vector<int16_t> pcm = synth::render(audio::sfxset::patch((audio::Sfx)i));
		const synth::Loudness l = synth::loudness(pcm);
		const std::string file = std::string(names[i]) + ".wav";
		if (!writeWav(dir + "/" + file, pcm)) {
			std::fprintf(stderr, "can't write %s\n", file.c_str());
			std::fclose(readme);
			return 1;
		}
		const size_t bytes = pcm.size() * 4; // on the console: 48 kHz stereo 16-bit
		total += bytes;
		std::fprintf(readme, "%-12s RMS %6.1f  peak %6.1f dB\n", file.c_str(), (double)l.rmsDb, (double)l.peakDb);
		std::printf("%-12s %4.0f ms  RMS %6.1f  peak %6.1f dB  %6zu bytes\n", file.c_str(), (double)pcm.size() * 1000 / synth::kRate,
		            (double)l.rmsDb, (double)l.peakDb, bytes);
	}
	std::printf("the live set: %zu bytes on the console\n", total);
	return std::fclose(readme) == 0 ? 0 : 1;
}
