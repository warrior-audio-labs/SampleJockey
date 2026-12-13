#define DR_WAV_IMPLEMENTATION
#include "SampleDecoder.hpp"
#include "dr_wav.h"

#include <cmath>
#include <cstdio>
#include <limits>

static const drwav_uint64 kMaxFrames = 2000000ULL;

const char* sampleDecodeFailureText(SampleDecodeFailure failure) {
	switch (failure) {
		case SampleDecodeFailure::Unsupported:
			return "unsupported WAV format";
		case SampleDecodeFailure::TooLong:
			return "file too long";
		case SampleDecodeFailure::CouldNotRead:
			return "could not read file";
		case SampleDecodeFailure::None:
		default:
			return "";
	}
}

bool decodeWavFile(const std::string& path, std::shared_ptr<DecodedSample>& out, SampleDecodeFailure& failure) {
	out.reset();
	failure = SampleDecodeFailure::None;

	std::FILE* probe = std::fopen(path.c_str(), "rb");
	if (!probe) {
		failure = SampleDecodeFailure::CouldNotRead;
		return false;
	}
	std::fclose(probe);

	drwav wav{};
	if (!drwav_init_file(&wav, path.c_str(), NULL)) {
		// Distinguish a vanished/unreadable file from an unsupported one.
		std::FILE* again = std::fopen(path.c_str(), "rb");
		if (!again) {
			failure = SampleDecodeFailure::CouldNotRead;
			return false;
		}
		std::fclose(again);
		failure = SampleDecodeFailure::Unsupported;
		return false;
	}

	bool ok = false;
	try {
		if (wav.container != drwav_container_riff && wav.container != drwav_container_rifx) {
			failure = SampleDecodeFailure::Unsupported;
		}
		else if (wav.channels != 1 && wav.channels != 2) {
			failure = SampleDecodeFailure::Unsupported;
		}
		else if (wav.sampleRate == 0) {
			failure = SampleDecodeFailure::Unsupported;
		}
		else if (wav.totalPCMFrameCount == 0) {
			failure = SampleDecodeFailure::Unsupported;
		}
		else {
			int bits = (int) wav.bitsPerSample;
			if (wav.fmt.validBitsPerSample > 0)
				bits = (int) wav.fmt.validBitsPerSample;
			bool formatOk = false;
			if (wav.translatedFormatTag == DR_WAVE_FORMAT_PCM && (bits == 16 || bits == 24))
				formatOk = true;
			if (wav.translatedFormatTag == DR_WAVE_FORMAT_IEEE_FLOAT && (bits == 32 || bits == 64))
				formatOk = true;
			if (!formatOk) {
				failure = SampleDecodeFailure::Unsupported;
			}
			else if (wav.totalPCMFrameCount > kMaxFrames) {
				failure = SampleDecodeFailure::TooLong;
			}
			else if (wav.sampleRate > (drwav_uint32) std::numeric_limits<std::int64_t>::max()) {
				failure = SampleDecodeFailure::Unsupported;
			}
			else {
				std::size_t frames = (std::size_t) wav.totalPCMFrameCount;
				std::size_t channels = (std::size_t) wav.channels;
				std::vector<float> interleaved(frames * channels);
				drwav_uint64 framesRead = drwav_read_pcm_frames_f32(&wav, wav.totalPCMFrameCount, interleaved.data());
				if (framesRead != wav.totalPCMFrameCount) {
					failure = SampleDecodeFailure::CouldNotRead;
				}
				else {
					auto decoded = std::make_shared<DecodedSample>();
					decoded->left.assign(frames, 0.f);
					decoded->right.assign(frames, 0.f);
					for (std::size_t i = 0; i < frames; i++) {
						float l = interleaved[i * channels];
						float r = (channels == 2) ? interleaved[i * channels + 1] : l;
						decoded->left[i] = std::isfinite(l) ? l : 0.f;
						decoded->right[i] = std::isfinite(r) ? r : 0.f;
					}
					decoded->sampleRate = (std::int64_t) wav.sampleRate;
					decoded->channels = (int) wav.channels;
					decoded->path = path;
					std::size_t slash = path.find_last_of("/\\");
					decoded->name = (slash == std::string::npos) ? path : path.substr(slash + 1);
					if (decoded->name.empty())
						decoded->name = path;
					out = decoded;
					ok = true;
				}
			}
		}
	}
	catch (...) {
		out.reset();
		if (failure == SampleDecodeFailure::None)
			failure = SampleDecodeFailure::CouldNotRead;
		ok = false;
	}

	drwav_uninit(&wav);
	return ok;
}
