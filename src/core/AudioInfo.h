// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// What the first bytes of the user's background music say about it (M3 Increment 18, Part 3, DEBUGTOOLS log only): the sample rate and the
// channel count of an MP3 or an Ogg Vorbis file, to tell a music file that SDL_mixer has to resample for the 48 kHz device from one that
// plays as it is. Pure and allocation-free so the host tests can link it; it only reads the bytes it is given.
#include <cstddef>
#include <cstdint>

namespace audioinfo {
struct Info {
	enum class Kind : unsigned char { Unknown, Mp3, Ogg } kind = Kind::Unknown;
	int rate = 0;     // Hz, 0 = not found
	int channels = 0; // 0 = not found
};

// Bytes an ID3v2 tag at the start takes (header included), 0 when there is none. Cover art makes tags of 200 KB and more, so a caller that only
// peeks at the start of a file reads these 10 bytes first and the rest from that offset.
inline size_t id3Size(const uint8_t* d, size_t n) {
	if (n < 10 || d[0] != 'I' || d[1] != 'D' || d[2] != '3') return 0;
	return 10 + (((size_t)(d[6] & 0x7f) << 21) | ((size_t)(d[7] & 0x7f) << 14) | ((size_t)(d[8] & 0x7f) << 7) | (size_t)(d[9] & 0x7f));
}

// MP3: skips an ID3v2 tag, looks for the first valid frame header (sync, version, layer III, bitrate and sample-rate indexes in range; two
// frames in a row are not required, the first 64 KB are scanned) and reads the rate and the channel mode from it.
inline Info parseMp3(const uint8_t* d, size_t n) {
	Info out;
	size_t i = id3Size(d, n); // may lie beyond n: the loop below then does not run
	static const int kRates[3][3] = {{44100, 48000, 32000}, {22050, 24000, 16000}, {11025, 12000, 8000}}; // MPEG 1, 2, 2.5
	const size_t end = n < i + 65536 ? n : i + 65536;
	for (; i + 4 <= end; i++) {
		if (d[i] != 0xff || (d[i + 1] & 0xe0) != 0xe0) continue;
		const int ver = (d[i + 1] >> 3) & 3;    // 0 = 2.5, 1 = reserved, 2 = 2, 3 = 1
		const int layer = (d[i + 1] >> 1) & 3;  // 1 = layer III
		const int bitrate = (d[i + 2] >> 4) & 15;
		const int rateIdx = (d[i + 2] >> 2) & 3;
		if (ver == 1 || layer != 1 || bitrate == 0 || bitrate == 15 || rateIdx == 3) continue;
		const int row = ver == 3 ? 0 : (ver == 2 ? 1 : 2);
		out.kind = Info::Kind::Mp3;
		out.rate = kRates[row][rateIdx];
		out.channels = ((d[i + 3] >> 6) & 3) == 3 ? 1 : 2;
		return out;
	}
	return out;
}

// Ogg Vorbis: the first page's payload starts with the identification header: 0x01 "vorbis", version (4), channels (1), rate (4, little endian).
inline Info parseOggVorbis(const uint8_t* d, size_t n) {
	Info out;
	if (n < 58 || d[0] != 'O' || d[1] != 'g' || d[2] != 'g' || d[3] != 'S') return out;
	const size_t segs = d[26];
	const size_t p = 27 + segs; // start of the first packet
	if (p + 16 > n || d[p] != 0x01 || d[p + 1] != 'v' || d[p + 2] != 'o' || d[p + 3] != 'r' || d[p + 4] != 'b' || d[p + 5] != 'i' || d[p + 6] != 's') return out;
	out.kind = Info::Kind::Ogg;
	out.channels = d[p + 11];
	out.rate = (int)((uint32_t)d[p + 12] | ((uint32_t)d[p + 13] << 8) | ((uint32_t)d[p + 14] << 16) | ((uint32_t)d[p + 15] << 24));
	return out;
}

// Tries Ogg first (unambiguous magic), then MP3.
inline Info parse(const uint8_t* d, size_t n) {
	Info o = parseOggVorbis(d, n);
	return o.kind != Info::Kind::Unknown ? o : parseMp3(d, n);
}
} // namespace audioinfo
