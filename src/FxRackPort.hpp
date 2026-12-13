#pragma once

// Electribe FX Rack Port v3 (16 ESX types plus Stutter and Reverse)
// Dependency-free per-sample ports of the 16 Electribe SX effects from the
// Electribe FX JUCE project, plus the additional Stutter and Reverse types.
// Specification source: the author's Electribe FX project
// (EffectParams.cpp / FxDsp.cpp, vendored snapshot v3).
// Consuming Rack modules vendor a snapshot of this header and its .cpp file
// and record kFxRackPortVersion in their own documentation.
//
// Level convention: processSample takes and returns Rack-scale volts
// (nominally around +/-5 V). Internally the signal is scaled by 0.2 into
// the JUCE-calibrated +/-1 domain and scaled back by 5 on output, matching
// the FD16 compressor/warmth scaling precedent in Warrior Audio Labs modules.

#include <cstdint>
#include <vector>

namespace efxrack {

static const int kFxRackPortVersion = 3;
static const int kNumEffectTypes = 18;

enum EffectType {
	FX_ChorusFlanger = 0,
	FX_Phaser,
	FX_RingMod,
	FX_Compressor,
	FX_Decimator,
	FX_Eq,
	FX_Lpf,
	FX_Hpf,
	FX_Reverb,
	FX_ModDelay,
	FX_GrainShifter,
	FX_TalkingMod,
	FX_PitchShifter,
	FX_Distortion,
	FX_BpmSyncDelay,
	FX_ShortDelay,
	// Additional shared types beyond the ESX sixteen, first used by Crossfire.
	FX_Stutter,
	FX_Reverse
};

struct EffectParamSpec {
	const char* id;
	const char* name;
	float minValue;
	float maxValue;
	float defaultValue;
	const char* unit;
	bool isNoteValue;
};

struct EffectTypeSpec {
	EffectType type;
	const char* id;
	const char* name;
	const char* group;
	EffectParamSpec edit1;
	EffectParamSpec edit2;
	// Third edit exists for the additional shared types (Stutter uses all
	// three). ESX types leave it unused (normalized 0.5).
	EffectParamSpec edit3;
};

const EffectTypeSpec& getEffectTypeSpec(int typeIndex);
int getEffectTypeCount();

// Normalized position (0..1) to actual spec value and back.
float normalizedToActual(const EffectParamSpec& spec, float normalized);
float actualToNormalized(const EffectParamSpec& spec, float actual);

// Shared 10-step tempo-note table (beats per step).
int tempoSyncStepCount();
float tempoSyncBeats(int index);
const char* tempoSyncLabel(int index);
int tempoSyncStepIndex(float normalized);

// Talking Modulator formant display: vowel index 0..4 for A E I O U.
int formantVowelIndex(float normalized);

struct SvFilterState {
	float x1 = 0.f, x2 = 0.f, y1 = 0.f, y2 = 0.f;
	void reset() {
		x1 = x2 = y1 = y2 = 0.f;
	}
	// RBJ biquad state-variable-style lowpass/highpass.
	// mode: 0 = lowpass, 1 = highpass
	float process(float in, float cutoffHz, float q, int mode, double sampleRate);
};

struct BiquadState {
	float x1 = 0.f, x2 = 0.f, y1 = 0.f, y2 = 0.f;
	float b0 = 1.f, b1 = 0.f, b2 = 0.f, a1 = 0.f, a2 = 0.f;
	void reset() {
		x1 = x2 = y1 = y2 = 0.f;
	}
	float process(float in) {
		float out = b0 * in + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
		x2 = x1;
		x1 = in;
		y2 = y1;
		y1 = out;
		return out;
	}
	void setLowShelf(double sampleRate, float freqHz, float q, float gainDb);
	void setHighShelf(double sampleRate, float freqHz, float q, float gainDb);
	void setBandPass(double sampleRate, float freqHz, float q);
};

struct FxProcessor {
public:
	FxProcessor();

	// Allocate buffers for the given type at the given sample rate and reset.
	// Call from the consuming module's preparation path (construction or
	// sample-rate change, UI thread when the type changes), never from the
	// audio thread during processing.
	void prepare(int typeIndex, double sampleRate);
	void setTempo(double bpm);
	// Normalized edit positions 0..1. A type change resets this processor,
	// following the Electribe FX precedent.
	void setParams(int typeIndex, float edit1Normalized, float edit2Normalized, float edit3Normalized = 0.5f);
	void setType(int typeIndex);
	void reset();
	// Restart tempo/modulation timing counters only. Buffers are not cleared.
	void retrigger();
	// inL/inR and outL/outR are Rack-scale volts.
	void processSample(float inL, float inR, float& outL, float& outR);

	int getType() const {
		return type_;
	}

private:
	int type_ = FX_ChorusFlanger;
	double sampleRate_ = 44100.0;
	double bpm_ = 120.0;
	float edit1_ = 0.5f;
	float edit2_ = 0.5f;
	float edit3_ = 0.5f;

	// Filters
	SvFilterState lpfL_, lpfR_, hpfL_, hpfR_;
	BiquadState eqLowL_, eqLowR_, eqHighL_, eqHighR_;
	BiquadState formantL_[3], formantR_[3];

	// Compressor (stereo-linked peak gain smoothing)
	float compGainDb_ = 0.f;

	// Decimator
	float decimatorPhase_ = 0.f;
	float decimatorHoldL_ = 0.f;
	float decimatorHoldR_ = 0.f;

	// Shared stereo delay buffer (Chorus, delays, Pitch Shifter)
	std::vector<float> delayBufL_, delayBufR_;
	int delayWritePos_ = 0;
	float delayCapSamples_ = 1.f;

	// Modulation phases (0..1 cycles)
	float chorusPhase_ = 0.f;
	float ringPhase_ = 0.f;
	float modPhase_ = 0.f;
	float pitchPhase_ = 0.f;

	// Phaser
	float phaserFeedbackState_[4][2] = {};

	// Reverb (Freeverb-style combs and allpasses, per channel)
	struct Comb {
		std::vector<float> buffer;
		int pos = 0;
		float last = 0.f;
	};
	Comb combsL_[8], combsR_[8];
	struct Allpass {
		std::vector<float> buffer;
		int pos = 0;
	};
	Allpass allpassL_[4], allpassR_[4];

	// Stutter (continuous capture-and-repeat)
	std::vector<float> stutterBufL_, stutterBufR_;
	int stutterWritePos_ = 0;
	int stutterCounter_ = 0;
	int stutterCaptureStart_ = 0;
	int stutterCaptureLen_ = 1;
	bool stutterHasCapture_ = false;
	bool stutterCapturePending_ = true;

	// Reverse (buffer-based and granular)
	std::vector<float> reverseBufL_, reverseBufR_;
	std::vector<float> reverseSnapL_, reverseSnapR_;
	int reverseWritePos_ = 0;
	int reverseCycleCounter_ = 0;
	int reverseCycleLen_ = 1;
	bool reverseCapturePending_ = true;
	uint32_t reverseRng_ = 0x12345678u;
	int reverseGrainOrder_[16] = {};

	// Grain shifter
	std::vector<float> grainBufL_, grainBufR_;
	int grainWritePos_ = 0;
	int grainCounter_ = 0;
	int grainInterval_ = 512;
	int grainLen_ = 256;
	int grainCaptureStart_ = 0;

	float actual1() const;
	float actual2() const;
	float readDelay(const std::vector<float>& buf, float delaySamples) const;
	void writeDelayStereo(float inL, float inR);
	float tempoSyncDelaySamples() const;
	void processDelayCommon(float inL, float inR, float& outL, float& outR, float delaySamples, float depthParameter, bool modulate, bool stereoCross);
	void prepareReverb(double sampleRate);
	float processReverbChannel(float in, bool leftChannel);
};

} // namespace efxrack
