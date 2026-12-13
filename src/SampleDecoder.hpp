#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// Decoded sample storage for Sample Jockey. Storage is always stereo;
// mono files are duplicated into both channels at decode time while
// `channels` retains the file's native channel count for display.
struct DecodedSample {
	std::vector<float> left;
	std::vector<float> right;
	std::int64_t sampleRate = 0;
	int channels = 0;
	std::string path;
	std::string name;

	bool loaded() const {
		return !left.empty();
	}
	std::size_t frames() const {
		return left.size();
	}
};

enum class SampleDecodeFailure {
	None,
	Unsupported,
	TooLong,
	CouldNotRead
};

// Decodes one WAV file with the vendored dr_wav decoder. Accepted:
// WAV (RIFF) PCM 16/24-bit or IEEE-float 32/64-bit, 1 or 2 channels,
// any positive sample rate, 1 to 2,000,000 frames. On failure returns
// false and sets `failure` to one of the three locked categories.
bool decodeWavFile(const std::string& path, std::shared_ptr<DecodedSample>& out, SampleDecodeFailure& failure);
const char* sampleDecodeFailureText(SampleDecodeFailure failure);
