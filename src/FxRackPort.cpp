// Electribe FX Rack Port v3 (16 ESX types plus Stutter and Reverse). See FxRackPort.hpp for the interface contract.
// Algorithms are per-sample ports of the JUCE implementations in the
// Electribe FX project (Source/FxDsp.cpp), following docs/Effect_Detail.md
// in this project. Internal processing uses a JUCE-style +/-1 nominal
// scale: inputs are scaled by 0.2 and outputs by 5 (Rack volts).

#include "FxRackPort.hpp"

#include <algorithm>
#include <cmath>

namespace efxrack {

static const float kPi = 3.14159265358979323846f;

static float clampf(float x, float lo, float hi) {
	return x < lo ? lo : (x > hi ? hi : x);
}
static int clampi(int x, int lo, int hi) {
	return x < lo ? lo : (x > hi ? hi : x);
}
static float sanitizef(float x) {
	return std::isfinite(x) ? x : 0.f;
}
static float jmapf(float x, float x0, float x1, float y0, float y1) {
	float t = (x1 == x0) ? 0.f : (x - x0) / (x1 - x0);
	return y0 + t * (y1 - y0);
}
// ---------------- Specification table ----------------
// Mirrors getEffectTypeSpecs() in the Electribe FX project's EffectParams.cpp.

static const EffectTypeSpec kSpecs[kNumEffectTypes] = {
	{FX_ChorusFlanger, "cho_flg", "Chorus/Flanger", "Stereo",
		{"speed", "Speed", 0.f, 127.f, 64.f, "", false},
		{"depth", "Depth", 0.f, 127.f, 64.f, "", false}, {"", "", 0.f, 1.f, 0.5f, "", false}},
	{FX_Phaser, "phaser", "Phaser", "Stereo",
		{"speed", "Speed", 0.f, 127.f, 64.f, "", false},
		{"depth", "Depth", 0.f, 127.f, 64.f, "", false}, {"", "", 0.f, 1.f, 0.5f, "", false}},
	{FX_RingMod, "ring_mod", "Ring Modulator", "Stereo",
		{"osc_freq", "OSC Freq", 0.f, 127.f, 64.f, "", false},
		{"balance", "Balance", 0.f, 127.f, 64.f, "", false}, {"", "", 0.f, 1.f, 0.5f, "", false}},
	{FX_Compressor, "compressor", "Compressor", "Stereo",
		{"sens", "Sensitivity", 0.f, 127.f, 64.f, "", false},
		{"attack", "Attack", 0.f, 127.f, 32.f, "", false}, {"", "", 0.f, 1.f, 0.5f, "", false}},
	{FX_Decimator, "decimator", "Decimator", "Stereo",
		{"freq", "Frequency", 0.f, 127.f, 64.f, "", false},
		{"bit", "Bit Depth", 0.f, 127.f, 64.f, "", false}, {"", "", 0.f, 1.f, 0.5f, "", false}},
	{FX_Eq, "eq", "EQ", "Stereo",
		{"low_gain", "Low Gain", -63.f, 63.f, 0.f, "dB", false},
		{"high_gain", "High Gain", -63.f, 63.f, 0.f, "dB", false}, {"", "", 0.f, 1.f, 0.5f, "", false}},
	{FX_Lpf, "lpf", "Low Pass Filter", "Stereo",
		{"cutoff", "Cutoff", 0.f, 127.f, 100.f, "", false},
		{"resonance", "Resonance", 0.f, 127.f, 10.f, "", false}, {"", "", 0.f, 1.f, 0.5f, "", false}},
	{FX_Hpf, "hpf", "High Pass Filter", "Stereo",
		{"cutoff", "Cutoff", 0.f, 127.f, 10.f, "", false},
		{"resonance", "Resonance", 0.f, 127.f, 10.f, "", false}, {"", "", 0.f, 1.f, 0.5f, "", false}},
	{FX_Reverb, "reverb", "Reverb", "Mono mix",
		{"time", "Time", 0.f, 127.f, 64.f, "", false},
		{"level", "Level", 0.f, 127.f, 64.f, "", false}, {"", "", 0.f, 1.f, 0.5f, "", false}},
	{FX_ModDelay, "mod_delay", "Modulation Delay", "Mono mix",
		{"time", "Time", 0.f, 127.f, 32.f, "", true},
		{"depth", "Depth", 0.f, 127.f, 64.f, "", false}, {"", "", 0.f, 1.f, 0.5f, "", false}},
	{FX_GrainShifter, "grain_shifter", "Grain Shifter", "Mono mix",
		{"speed", "Speed", 1.f, 127.f, 64.f, "", false},
		{"balance", "Balance", 0.f, 127.f, 64.f, "", false}, {"", "", 0.f, 1.f, 0.5f, "", false}},
	{FX_TalkingMod, "talking_mod", "Talking Modulator", "Mono mix",
		{"formant", "Formant", 0.f, 127.f, 64.f, "", false},
		{"offset", "Offset", -63.f, 63.f, 0.f, "", false}, {"", "", 0.f, 1.f, 0.5f, "", false}},
	{FX_PitchShifter, "pitch_shifter", "Pitch Shifter", "Mono mix",
		{"pitch", "Pitch", -2400.f, 2400.f, 0.f, "cents", false},
		{"balance", "Balance", 0.f, 127.f, 64.f, "", false}, {"", "", 0.f, 1.f, 0.5f, "", false}},
	{FX_Distortion, "distortion", "Distortion", "Mono mix",
		{"gain", "Gain", 0.f, 127.f, 64.f, "", false},
		{"level", "Level", 0.f, 127.f, 64.f, "", false}, {"", "", 0.f, 1.f, 0.5f, "", false}},
	{FX_BpmSyncDelay, "bpm_sync_delay", "BPM Sync Delay", "Stereo cross",
		{"time", "Time", 0.f, 127.f, 32.f, "", true},
		{"depth", "Depth", 0.f, 127.f, 64.f, "", false}, {"", "", 0.f, 1.f, 0.5f, "", false}},
	{FX_ShortDelay, "short_delay", "Short Delay", "Stereo cross",
		{"time", "Time", 0.f, 127.f, 32.f, "", false},
		{"depth", "Depth", 0.f, 127.f, 64.f, "", false}, {"", "", 0.f, 1.f, 0.5f, "", false}},
	// Additional shared types beyond the ESX sixteen (first used by Crossfire).
	// Stutter Edit 1 is a stepped division index normalized over 4 steps
	// (1/4, 1/8, 1/16, 1/32 beat), Edit 2 is capture length in beats
	// (0.25 to 4 exponential), Edit 3 is Amount percent.
	{FX_Stutter, "stutter", "Stutter", "Additional",
		{"division", "Division", 0.f, 127.f, 85.f, "", false},
		{"length", "Length", 0.f, 127.f, 64.f, "", false},
		{"amount", "Amount", 0.f, 127.f, 127.f, "%", false}},
	// Reverse Edit 1 is a stepped length index over 9 snap beat values
	// (1/16 to 4 beats), Edit 2 is Mode (0 = Buffer-based, 1 = Granular).
	{FX_Reverse, "reverse", "Reverse", "Additional",
		{"length", "Length", 0.f, 127.f, 95.f, "", false},
		{"mode", "Mode", 0.f, 127.f, 0.f, "", false},
		{"", "", 0.f, 1.f, 0.5f, "", false}},
};

const EffectTypeSpec& getEffectTypeSpec(int typeIndex) {
	int idx = typeIndex < 0 ? 0 : (typeIndex >= kNumEffectTypes ? kNumEffectTypes - 1 : typeIndex);
	return kSpecs[idx];
}

int getEffectTypeCount() {
	return kNumEffectTypes;
}

float normalizedToActual(const EffectParamSpec& spec, float normalized) {
	float n = clampf(sanitizef(normalized), 0.f, 1.f);
	return spec.minValue + n * (spec.maxValue - spec.minValue);
}

float actualToNormalized(const EffectParamSpec& spec, float actual) {
	float range = spec.maxValue - spec.minValue;
	if (range <= 0.f)
		return 0.f;
	return clampf((sanitizef(actual) - spec.minValue) / range, 0.f, 1.f);
}

static const int kTempoSyncSteps = 10;
static const float kTempoSyncBeats[kTempoSyncSteps] = {
	1.f / 64.f, 1.f / 32.f, 1.f / 16.f, 1.f / 8.f, 1.f / 6.f,
	1.f / 4.f, 1.f / 3.f, 1.f / 2.f, 3.f / 4.f, 1.f / 1.f
};
static const char* kTempoSyncLabels[kTempoSyncSteps] = {
	"1/64", "1/32", "1/16", "1/8", "1/6", "1/4", "1/3", "1/2", "3/4", "1/1"
};

int tempoSyncStepCount() {
	return kTempoSyncSteps;
}

float tempoSyncBeats(int index) {
	int i = index < 0 ? 0 : (index >= kTempoSyncSteps ? kTempoSyncSteps - 1 : index);
	return kTempoSyncBeats[i];
}

const char* tempoSyncLabel(int index) {
	int i = index < 0 ? 0 : (index >= kTempoSyncSteps ? kTempoSyncSteps - 1 : index);
	return kTempoSyncLabels[i];
}

int tempoSyncStepIndex(float normalized) {
	float n = clampf(sanitizef(normalized), 0.f, 1.f);
	int idx = (int) std::round(n * (float)(kTempoSyncSteps - 1));
	return idx < 0 ? 0 : (idx >= kTempoSyncSteps ? kTempoSyncSteps - 1 : idx);
}

int formantVowelIndex(float normalized) {
	float n = clampf(sanitizef(normalized), 0.f, 1.f) * 4.f;
	int idx = (int) std::round(n);
	return idx < 0 ? 0 : (idx > 4 ? 4 : idx);
}

// ---------------- Filters ----------------

float SvFilterState::process(float in, float cutoffHz, float q, int mode, double sampleRate) {
	// RBJ biquad lowpass/highpass with the same cutoff/Q mapping the
	// JUCE TPT design used. (The previous TPT integrator equations in
	// this port were garbled and produced a badly attenuated passband
	// with weak slopes; verified by frequency-response regression tests.)
	double sr = sampleRate > 0.0 ? sampleRate : 44100.0;
	float fc = clampf(sanitizef(cutoffHz), 10.f, (float) (sr * 0.45));
	float qq = std::max(sanitizef(q), 0.1f);
	double w = 2.0 * (double) kPi * (double) fc / sr;
	double cosw = std::cos(w);
	double alpha = std::sin(w) / (2.0 * (double) qq);
	double b0, b1, b2;
	if (mode == 1) {
		b0 = (1.0 + cosw) * 0.5;
		b1 = -(1.0 + cosw);
		b2 = (1.0 + cosw) * 0.5;
	}
	else {
		b0 = (1.0 - cosw) * 0.5;
		b1 = 1.0 - cosw;
		b2 = (1.0 - cosw) * 0.5;
	}
	double a0 = 1.0 + alpha;
	double a1 = -2.0 * cosw;
	double a2 = 1.0 - alpha;
	double inv = (a0 != 0.0) ? 1.0 / a0 : 0.0;
	float y = (float) (b0 * inv) * in + (float) (b1 * inv) * x1 + (float) (b2 * inv) * x2
		- (float) (a1 * inv) * y1 - (float) (a2 * inv) * y2;
	x2 = x1;
	x1 = in;
	y2 = y1;
	y1 = y;
	return y;
}

static void shelfCoeffs(BiquadState& b, double sr, float freq, float q, float gainDb, bool lowShelf) {
	double A = std::pow(10.0, (double) gainDb / 40.0);
	double w = 2.0 * kPi * (double) freq / sr;
	double alpha = std::sin(w) / (2.0 * (double) q);
	double cosw = std::cos(w);
	double b0, b1, b2, a0, a1, a2;
	if (lowShelf) {
		b0 = A * ((A + 1) - (A - 1) * cosw + 2 * std::sqrt(A) * alpha);
		b1 = 2 * A * ((A - 1) - (A + 1) * cosw);
		b2 = A * ((A + 1) - (A - 1) * cosw - 2 * std::sqrt(A) * alpha);
	}
	else {
		b0 = A * ((A + 1) + (A - 1) * cosw + 2 * std::sqrt(A) * alpha);
		b1 = -2 * A * ((A - 1) + (A + 1) * cosw);
		b2 = A * ((A + 1) + (A - 1) * cosw - 2 * std::sqrt(A) * alpha);
	}
	if (lowShelf) {
		a0 = (A + 1) + (A - 1) * cosw + 2 * std::sqrt(A) * alpha;
		a1 = -2 * ((A - 1) + (A + 1) * cosw);
		a2 = (A + 1) + (A - 1) * cosw - 2 * std::sqrt(A) * alpha;
	}
	else {
		// High shelf denominator mirrors the low shelf (sign of the
		// (A-1)*cos terms flips, and a1 mirrors accordingly); sharing the
		// low-shelf denominator would make b == A*a, a constant gain.
		a0 = (A + 1) - (A - 1) * cosw + 2 * std::sqrt(A) * alpha;
		a1 = 2 * ((A - 1) - (A + 1) * cosw);
		a2 = (A + 1) - (A - 1) * cosw - 2 * std::sqrt(A) * alpha;
	}
	double inv = (a0 != 0.0) ? 1.0 / a0 : 0.0;
	b.b0 = (float) (b0 * inv);
	b.b1 = (float) (b1 * inv);
	b.b2 = (float) (b2 * inv);
	b.a1 = (float) (a1 * inv);
	b.a2 = (float) (a2 * inv);
}

static void bandPassCoeffs(BiquadState& b, double sr, float freq, float q) {
	double w = 2.0 * kPi * (double) freq / sr;
	double alpha = std::sin(w) / (2.0 * (double) q);
	double cosw = std::cos(w);
	double b0 = alpha; // constant skirt gain (peak gain 1), matching JUCE makeBandPass
	double a0 = 1.0 + alpha;
	double a1 = -2.0 * cosw;
	double a2 = 1.0 - alpha;
	double inv = (a0 != 0.0) ? 1.0 / a0 : 0.0;
	b.b0 = (float) (b0 * inv);
	b.b1 = 0.f;
	b.b2 = (float) (-b0 * inv);
	b.a1 = (float) (a1 * inv);
	b.a2 = (float) (a2 * inv);
}

void BiquadState::setLowShelf(double sampleRate, float freqHz, float q, float gainDb) {
	shelfCoeffs(*this, sampleRate, freqHz, q, gainDb, true);
}

void BiquadState::setHighShelf(double sampleRate, float freqHz, float q, float gainDb) {
	shelfCoeffs(*this, sampleRate, freqHz, q, gainDb, false);
}

void BiquadState::setBandPass(double sampleRate, float freqHz, float q) {
	bandPassCoeffs(*this, sampleRate, freqHz, q);
}

// ---------------- Processor ----------------

FxProcessor::FxProcessor() {
}

static int clampTypeIndex(int t) {
	return t < 0 ? 0 : (t >= kNumEffectTypes ? kNumEffectTypes - 1 : t);
}

void FxProcessor::prepare(int typeIndex, double sampleRate) {
	type_ = clampTypeIndex(typeIndex);
	sampleRate_ = (std::isfinite(sampleRate) && sampleRate > 0.0) ? std::min(sampleRate, 768000.0) : 44100.0;

	// Per-type buffer caps in seconds (see docs/Effect_Detail.md).
	float delayCapSec = 0.f;
	float grainCapSec = 0.f;
	switch (type_) {
		case FX_ChorusFlanger: delayCapSec = 0.032f; break;
		case FX_PitchShifter: delayCapSec = 0.5f; break;
		case FX_ModDelay:
		case FX_BpmSyncDelay: delayCapSec = 2.0f; break;
		case FX_ShortDelay: delayCapSec = 0.2f; break;
		case FX_GrainShifter: grainCapSec = 0.5f; break;
		default: break;
	}
	int delaySize = std::max(1, (int) std::ceil(sampleRate_ * (double) delayCapSec));
	delayBufL_.assign((size_t) delaySize, 0.f);
	delayBufR_.assign((size_t) delaySize, 0.f);
	delayCapSamples_ = (float) delaySize;

	int grainSize = std::max(1, (int) std::ceil(sampleRate_ * (double) grainCapSec));
	grainBufL_.assign((size_t) grainSize, 0.f);
	grainBufR_.assign((size_t) grainSize, 0.f);
	if (delaySize <= 1) {
		delayBufL_.shrink_to_fit();
		delayBufR_.shrink_to_fit();
	}
	if (grainSize <= 1) {
		grainBufL_.shrink_to_fit();
		grainBufR_.shrink_to_fit();
	}

	if (type_ == FX_Stutter) {
		int stutterSize = std::max(1, (int) std::ceil(sampleRate_ * 0.5));
		stutterBufL_.assign((size_t) stutterSize, 0.f);
		stutterBufR_.assign((size_t) stutterSize, 0.f);
	}
	else {
		stutterBufL_.clear();
		stutterBufL_.shrink_to_fit();
		stutterBufR_.clear();
		stutterBufR_.shrink_to_fit();
	}
	if (type_ == FX_Reverse) {
		int reverseSize = std::max(1, (int) std::ceil(sampleRate_ * 8.0));
		reverseBufL_.assign((size_t) reverseSize, 0.f);
		reverseBufR_.assign((size_t) reverseSize, 0.f);
		reverseSnapL_.assign((size_t) reverseSize, 0.f);
		reverseSnapR_.assign((size_t) reverseSize, 0.f);
	}
	else {
		reverseBufL_.clear();
		reverseBufL_.shrink_to_fit();
		reverseBufR_.clear();
		reverseBufR_.shrink_to_fit();
		reverseSnapL_.clear();
		reverseSnapL_.shrink_to_fit();
		reverseSnapR_.clear();
		reverseSnapR_.shrink_to_fit();
	}

	if (type_ == FX_Reverb) {
		prepareReverb(sampleRate_);
	}
	else {
		for (int i = 0; i < 8; i++) {
			combsL_[i].buffer.clear();
			combsL_[i].buffer.shrink_to_fit();
			combsL_[i].pos = 0;
			combsR_[i].buffer.clear();
			combsR_[i].buffer.shrink_to_fit();
			combsR_[i].pos = 0;
		}
		for (int i = 0; i < 4; i++) {
			allpassL_[i].buffer.clear();
			allpassL_[i].buffer.shrink_to_fit();
			allpassL_[i].pos = 0;
			allpassR_[i].buffer.clear();
			allpassR_[i].buffer.shrink_to_fit();
			allpassR_[i].pos = 0;
		}
	}
	reset();
}

void FxProcessor::prepareReverb(double sampleRate) {
	static const float combTuning[8] = {1116.f, 1188.f, 1277.f, 1356.f, 1422.f, 1491.f, 1557.f, 1617.f};
	static const float allpassTuning[4] = {556.f, 441.f, 341.f, 225.f};
	float scale = (float) (sampleRate / 44100.0);
	int spread = std::max(0, (int) std::round(23.f * scale));
	for (int i = 0; i < 8; i++) {
		int sizeL = std::max(1, (int) std::round(combTuning[i] * scale));
		int sizeR = std::max(1, (int) std::round(combTuning[i] * scale) + spread);
		combsL_[i].buffer.assign((size_t) sizeL, 0.f);
		combsL_[i].pos = 0;
		combsL_[i].last = 0.f;
		combsR_[i].buffer.assign((size_t) sizeR, 0.f);
		combsR_[i].pos = 0;
		combsR_[i].last = 0.f;
	}
	for (int i = 0; i < 4; i++) {
		int size = std::max(1, (int) std::round(allpassTuning[i] * scale));
		allpassL_[i].buffer.assign((size_t) size, 0.f);
		allpassL_[i].pos = 0;
		allpassR_[i].buffer.assign((size_t) size, 0.f);
		allpassR_[i].pos = 0;
	}
}

void FxProcessor::setTempo(double bpm) {
	bpm_ = (std::isfinite(bpm) && bpm > 1.0) ? bpm : 120.0;
}

void FxProcessor::setType(int typeIndex) {
	int t = clampTypeIndex(typeIndex);
	if (t == type_)
		return;
	type_ = t;
	reset();
}

void FxProcessor::setParams(int typeIndex, float edit1Normalized, float edit2Normalized, float edit3Normalized) {
	int t = clampTypeIndex(typeIndex);
	float e1 = clampf(sanitizef(edit1Normalized), 0.f, 1.f);
	float e2 = clampf(sanitizef(edit2Normalized), 0.f, 1.f);
	float e3 = clampf(sanitizef(edit3Normalized), 0.f, 1.f);
	if (t != type_) {
		type_ = t;
		edit1_ = e1;
		edit2_ = e2;
		edit3_ = e3;
		reset();
		return;
	}
	edit1_ = e1;
	edit2_ = e2;
	edit3_ = e3;
}

void FxProcessor::reset() {
	lpfL_.reset();
	lpfR_.reset();
	hpfL_.reset();
	hpfR_.reset();
	eqLowL_.reset();
	eqLowR_.reset();
	eqHighL_.reset();
	eqHighR_.reset();
	for (int i = 0; i < 3; i++) {
		formantL_[i].reset();
		formantR_[i].reset();
	}
	compGainDb_ = 0.f;
	decimatorPhase_ = 0.f;
	decimatorHoldL_ = 0.f;
	decimatorHoldR_ = 0.f;
	for (size_t i = 0; i < delayBufL_.size(); i++)
		delayBufL_[i] = 0.f;
	for (size_t i = 0; i < delayBufR_.size(); i++)
		delayBufR_[i] = 0.f;
	delayWritePos_ = 0;
	chorusPhase_ = 0.f;
	ringPhase_ = 0.f;
	modPhase_ = 0.f;
	pitchPhase_ = 0.f;
	for (int i = 0; i < 4; i++) {
		phaserFeedbackState_[i][0] = 0.f;
		phaserFeedbackState_[i][1] = 0.f;
	}
	for (size_t i = 0; i < grainBufL_.size(); i++)
		grainBufL_[i] = 0.f;
	for (size_t i = 0; i < grainBufR_.size(); i++)
		grainBufR_[i] = 0.f;
	grainWritePos_ = 0;
	grainCounter_ = 0;
	grainInterval_ = 512;
	grainLen_ = 256;
	grainCaptureStart_ = 0;
	for (size_t i = 0; i < stutterBufL_.size(); i++)
		stutterBufL_[i] = 0.f;
	for (size_t i = 0; i < stutterBufR_.size(); i++)
		stutterBufR_[i] = 0.f;
	stutterWritePos_ = 0;
	stutterCounter_ = 0;
	stutterCaptureStart_ = 0;
	stutterCaptureLen_ = 1;
	stutterHasCapture_ = false;
	stutterCapturePending_ = true;
	for (size_t i = 0; i < reverseBufL_.size(); i++)
		reverseBufL_[i] = 0.f;
	for (size_t i = 0; i < reverseBufR_.size(); i++)
		reverseBufR_[i] = 0.f;
	for (size_t i = 0; i < reverseSnapL_.size(); i++)
		reverseSnapL_[i] = 0.f;
	for (size_t i = 0; i < reverseSnapR_.size(); i++)
		reverseSnapR_[i] = 0.f;
	reverseWritePos_ = 0;
	reverseCycleCounter_ = 0;
	reverseCycleLen_ = 1;
	reverseCapturePending_ = true;
	reverseRng_ = 0x12345678u;
	for (int i = 0; i < 16; i++)
		reverseGrainOrder_[i] = i;
	for (int i = 0; i < 8; i++) {
		std::fill(combsL_[i].buffer.begin(), combsL_[i].buffer.end(), 0.f);
		std::fill(combsR_[i].buffer.begin(), combsR_[i].buffer.end(), 0.f);
		combsL_[i].pos = 0;
		combsL_[i].last = 0.f;
		combsR_[i].pos = 0;
		combsR_[i].last = 0.f;
	}
	for (int i = 0; i < 4; i++) {
		std::fill(allpassL_[i].buffer.begin(), allpassL_[i].buffer.end(), 0.f);
		std::fill(allpassR_[i].buffer.begin(), allpassR_[i].buffer.end(), 0.f);
		allpassL_[i].pos = 0;
		allpassR_[i].pos = 0;
	}
}

void FxProcessor::retrigger() {
	chorusPhase_ = 0.f;
	ringPhase_ = 0.f;
	modPhase_ = 0.f;
	pitchPhase_ = 0.f;
	grainCounter_ = 0;
	grainCaptureStart_ = grainWritePos_;
	stutterCapturePending_ = true;
	reverseCapturePending_ = true;
	reverseCycleCounter_ = 0;
}

float FxProcessor::actual1() const {
	return normalizedToActual(getEffectTypeSpec(type_).edit1, edit1_);
}

float FxProcessor::actual2() const {
	return normalizedToActual(getEffectTypeSpec(type_).edit2, edit2_);
}

float FxProcessor::readDelay(const std::vector<float>& buf, float delaySamples) const {
	int size = (int) buf.size();
	if (size <= 1)
		return 0.f;
	float readPos = (float) delayWritePos_ - delaySamples;
	while (readPos < 0.f)
		readPos += (float) size;
	while (readPos >= (float) size)
		readPos -= (float) size;
	int i0 = (int) readPos % size;
	int i1 = (i0 + 1) % size;
	float frac = readPos - std::floor(readPos);
	return buf[(size_t) i0] * (1.f - frac) + buf[(size_t) i1] * frac;
}

void FxProcessor::writeDelayStereo(float inL, float inR) {
	if (!delayBufL_.empty())
		delayBufL_[(size_t) delayWritePos_] = inL;
	if (!delayBufR_.empty())
		delayBufR_[(size_t) delayWritePos_] = inR;
}

float FxProcessor::tempoSyncDelaySamples() const {
	int idx = tempoSyncStepIndex(edit1_);
	float beats = tempoSyncBeats(idx);
	double secPerBeat = 60.0 / std::max(1.0, bpm_);
	return (float) (beats * secPerBeat * sampleRate_);
}

void FxProcessor::processDelayCommon(float inL, float inR, float& outL, float& outR, float delaySamples, float depthParameter, bool modulate, bool stereoCross) {
	float sr = (float) std::max(1.0, sampleRate_);
	float wetMix = clampf(depthParameter, 0.f, 0.95f);
	float fb = clampf(depthParameter * 0.75f, 0.f, 0.85f);
	float maxDelay = std::max(1.f, delayCapSamples_ - 2.f);

	float mod = 0.f;
	if (modulate) {
		modPhase_ += 0.25f / sr;
		if (modPhase_ > 1.f)
			modPhase_ -= 1.f;
		mod = std::sin(modPhase_ * 2.f * kPi) * (sr * 0.003f) * clampf(depthParameter, 0.f, 1.f);
	}

	float delayClamped = clampf(delaySamples + mod, 1.f, maxDelay);
	float dL = readDelay(delayBufL_, delayClamped);
	float dR = readDelay(delayBufR_, delayClamped);
	float wetL = stereoCross ? dR : dL;
	float wetR = stereoCross ? dL : dR;

	writeDelayStereo(inL + wetL * fb, inR + wetR * fb);
	outL = clampf(inL * (1.f - wetMix * 0.5f) + wetL * wetMix, -1.5f, 1.5f);
	outR = clampf(inR * (1.f - wetMix * 0.5f) + wetR * wetMix, -1.5f, 1.5f);

	if ((int) delayBufL_.size() > 1)
		delayWritePos_ = (delayWritePos_ + 1) % (int) delayBufL_.size();
}

float FxProcessor::processReverbChannel(float in, bool leftChannel) {
	Comb* combs = leftChannel ? combsL_ : combsR_;
	Allpass* allpasses = leftChannel ? allpassL_ : allpassR_;
	float roomSize = clampf(edit1_, 0.f, 1.f);
	float feedback = 0.7f + 0.28f * roomSize;
	const float damp1 = 0.35f;
	const float damp2 = 0.65f;

	float sum = 0.f;
	for (int i = 0; i < 8; i++) {
		std::vector<float>& buf = combs[i].buffer;
		if (buf.empty())
			continue;
		float out = buf[(size_t) combs[i].pos];
		combs[i].last = combs[i].last * damp1 + out * damp2;
		buf[(size_t) combs[i].pos] = in + combs[i].last * feedback;
		combs[i].pos = (combs[i].pos + 1) % (int) buf.size();
		sum += out;
	}
	float wet = sum * 0.015f;
	for (int i = 0; i < 4; i++) {
		std::vector<float>& buf = allpasses[i].buffer;
		if (buf.empty())
			continue;
		float delayed = buf[(size_t) allpasses[i].pos];
		float out = -wet + delayed;
		buf[(size_t) allpasses[i].pos] = wet + out * 0.5f;
		allpasses[i].pos = (allpasses[i].pos + 1) % (int) buf.size();
		wet = out;
	}
	float wetLevel = clampf(edit2_, 0.f, 1.f);
	return in * 1.0f + wet * wetLevel;
}

void FxProcessor::processSample(float inL, float inR, float& outL, float& outR) {
	// Rack volts in, JUCE-scaled domain inside, back out by 5.
	float xL = sanitizef(inL) * 0.2f;
	float xR = sanitizef(inR) * 0.2f;
	float yL = xL;
	float yR = xR;
	float sr = (float) std::max(1.0, sampleRate_);

	switch (type_) {
		case FX_Lpf: {
			float cutoff = jmapf(edit1_, 0.f, 1.f, 40.f, 18000.f);
			float q = jmapf(edit2_, 0.f, 1.f, 0.3f, 12.f);
			yL = lpfL_.process(xL, cutoff, q, 0, sampleRate_);
			yR = lpfR_.process(xR, cutoff, q, 0, sampleRate_);
			break;
		}
		case FX_Hpf: {
			float cutoff = jmapf(edit1_, 0.f, 1.f, 20.f, 12000.f);
			float q = jmapf(edit2_, 0.f, 1.f, 0.3f, 12.f);
			yL = hpfL_.process(xL, cutoff, q, 1, sampleRate_);
			yR = hpfR_.process(xR, cutoff, q, 1, sampleRate_);
			break;
		}
		case FX_Eq: {
			float lowDb = jmapf(edit1_, 0.f, 1.f, -18.f, 18.f);
			float highDb = jmapf(edit2_, 0.f, 1.f, -18.f, 18.f);
			double useSr = std::max(44100.0, sampleRate_);
			eqLowL_.setLowShelf(useSr, 120.f, 0.7f, lowDb);
			eqLowR_.setLowShelf(useSr, 120.f, 0.7f, lowDb);
			eqHighL_.setHighShelf(useSr, 6000.f, 0.7f, highDb);
			eqHighR_.setHighShelf(useSr, 6000.f, 0.7f, highDb);
			yL = eqHighL_.process(eqLowL_.process(xL));
			yR = eqHighR_.process(eqLowR_.process(xR));
			break;
		}
		case FX_Distortion: {
			float gainAmt = jmapf(edit1_, 0.f, 1.f, 1.f, 20.f);
			float outLevel = jmapf(edit2_, 0.f, 1.f, 0.f, 1.2f);
			yL = std::tanh(xL * gainAmt) * outLevel;
			yR = std::tanh(xR * gainAmt) * outLevel;
			break;
		}
		case FX_Compressor: {
			float sens = clampf(edit1_, 0.f, 1.f);
			float thresholdDb = jmapf(sens, 0.f, 1.f, 0.f, -40.f);
			float ratio = jmapf(sens, 0.f, 1.f, 1.2f, 8.f);
			float attackSec = jmapf(edit2_, 0.f, 1.f, 0.001f, 0.1f);
			const float releaseSec = 0.12f;
			float level = std::max(std::fabs(xL), std::fabs(xR));
			float levelDb = 20.f * std::log10(std::max(level, 1e-12f));
			float targetDb = 0.f;
			if (levelDb > thresholdDb)
				targetDb = -(levelDb - thresholdDb) * (1.f - 1.f / ratio);
			float tau = (targetDb < compGainDb_) ? attackSec : releaseSec;
			float coeff = std::exp(-1.f / std::max(1e-6f, tau * sr));
			compGainDb_ = coeff * compGainDb_ + (1.f - coeff) * targetDb;
			float gainLin = std::pow(10.f, compGainDb_ / 20.f);
			yL = xL * gainLin;
			yR = xR * gainLin;
			break;
		}
		case FX_Decimator: {
			float holdSamples = jmapf(clampf(edit1_, 0.f, 1.f), 0.f, 1.f, 1.f, 64.f);
			float bits = std::max(2.f, jmapf(clampf(edit2_, 0.f, 1.f), 0.f, 1.f, 16.f, 3.f));
			float levels = std::pow(2.f, bits - 1.f);
			decimatorPhase_ += 1.f;
			bool update = decimatorPhase_ >= holdSamples;
			if (update)
				decimatorPhase_ -= holdSamples;
			if (update) {
				decimatorHoldL_ = std::round(xL * levels) / levels;
				decimatorHoldR_ = std::round(xR * levels) / levels;
			}
			yL = decimatorHoldL_;
			yR = decimatorHoldR_;
			break;
		}
		case FX_Reverb: {
			if (!combsL_[0].buffer.empty())
				yL = processReverbChannel(xL, true);
			if (!combsR_[0].buffer.empty())
				yR = processReverbChannel(xR, false);
			break;
		}
		case FX_ModDelay: {
			float d = tempoSyncDelaySamples();
			float fbMapped = jmapf(clampf(edit2_, 0.f, 1.f), 0.f, 1.f, 0.05f, 0.8f);
			processDelayCommon(xL, xR, yL, yR, d, fbMapped, true, false);
			break;
		}
		case FX_BpmSyncDelay: {
			float d = tempoSyncDelaySamples();
			float fbMapped = jmapf(clampf(edit2_, 0.f, 1.f), 0.f, 1.f, 0.05f, 0.85f);
			processDelayCommon(xL, xR, yL, yR, d, fbMapped, false, true);
			break;
		}
		case FX_ShortDelay: {
			float d = jmapf(clampf(edit1_, 0.f, 1.f), 0.f, 1.f, 10.f, sr * 0.2f);
			float fbMapped = jmapf(clampf(edit2_, 0.f, 1.f), 0.f, 1.f, 0.05f, 0.85f);
			processDelayCommon(xL, xR, yL, yR, d, fbMapped, false, true);
			break;
		}
		case FX_ChorusFlanger: {
			float speedHz = jmapf(edit1_, 0.f, 1.f, 0.1f, 5.f);
			float depth = clampf(edit2_, 0.f, 1.f);
			chorusPhase_ += speedHz / sr;
			if (chorusPhase_ > 1.f)
				chorusPhase_ -= 1.f;
			float lfo = std::sin(chorusPhase_ * 2.f * kPi) * 0.5f + 0.5f;
			float baseMs = jmapf(depth, 0.f, 1.f, 2.f, 8.f);
			float modMs = jmapf(depth, 0.f, 1.f, 0.5f, 6.f);
			float dSamp = (baseMs + lfo * modMs) * 0.001f * sr;
			float dClamped = clampf(dSamp, 1.f, std::max(1.f, delayCapSamples_ - 2.f));
			float delayedL = readDelay(delayBufL_, dClamped);
			float delayedR = readDelay(delayBufR_, dClamped);
			writeDelayStereo(xL, xR);
			float mix = jmapf(depth, 0.f, 1.f, 0.2f, 0.7f);
			yL = xL * (1.f - mix) + delayedL * mix;
			yR = xR * (1.f - mix) + delayedR * mix;
			if ((int) delayBufL_.size() > 1)
				delayWritePos_ = (delayWritePos_ + 1) % (int) delayBufL_.size();
			break;
		}
		case FX_Phaser: {
			float rateHz = jmapf(edit1_, 0.f, 1.f, 0.1f, 10.f);
			float depth = clampf(edit2_, 0.f, 1.f);
			// Reuse ringPhase_ as the phaser LFO phase (types are exclusive).
			ringPhase_ += rateHz / sr;
			if (ringPhase_ > 1.f)
				ringPhase_ -= std::floor(ringPhase_);
			float lfo = std::sin(ringPhase_ * 2.f * kPi);
			float freq = 1000.f * std::pow(2.f, depth * lfo);
			float ff = clampf(freq, 10.f, sr * 0.45f);
			float mod = std::tan(kPi * ff / sr);
			float coeff = (1.f - mod) / (1.f + mod);
			// Four allpass stages per channel, feedback 0.2, internal mix 0.5.
			float inL2 = xL + phaserFeedbackState_[3][0] * 0.2f;
			float inR2 = xR + phaserFeedbackState_[3][1] * 0.2f;
			float stageInL = inL2;
			float stageInR = inR2;
			float wetL = stageInL;
			float wetR = stageInR;
			for (int i = 0; i < 4; i++) {
				float outL = coeff * stageInL + phaserFeedbackState_[i][0];
				phaserFeedbackState_[i][0] = stageInL - coeff * outL;
				float outR = coeff * stageInR + phaserFeedbackState_[i][1];
				phaserFeedbackState_[i][1] = stageInR - coeff * outR;
				stageInL = outL;
				stageInR = outR;
				wetL = outL;
				wetR = outR;
			}
			yL = xL * 0.5f + wetL * 0.5f;
			yR = xR * 0.5f + wetR * 0.5f;
			break;
		}
		case FX_RingMod: {
			float freq = jmapf(edit1_, 0.f, 1.f, 20.f, 2000.f);
			float balance = clampf(edit2_, 0.f, 1.f);
			ringPhase_ += freq / sr;
			if (ringPhase_ > 1.f)
				ringPhase_ -= std::floor(ringPhase_);
			float mod = std::sin(ringPhase_ * 2.f * kPi);
			yL = xL * (1.f - balance) + (xL * mod) * balance;
			yR = xR * (1.f - balance) + (xR * mod) * balance;
			break;
		}
		case FX_PitchShifter: {
			float cents = clampf(actual1(), -2400.f, 2400.f);
			float ratio = std::pow(2.f, cents / 1200.f);
			float balance = clampf(edit2_, 0.f, 1.f);
			if (std::fabs(ratio - 1.f) >= 0.001f) {
				writeDelayStereo(xL, xR);
				float grainSize = sr * 0.06f;
				float ph1 = pitchPhase_;
				float ph2 = pitchPhase_ + 0.5f;
				if (ph2 >= 1.f)
					ph2 -= 1.f;
				float w1 = 0.5f - 0.5f * std::cos(ph1 * 2.f * kPi);
				float w2 = 0.5f - 0.5f * std::cos(ph2 * 2.f * kPi);
				float d1 = 1.f + ph1 * grainSize;
				float d2 = 1.f + ph2 * grainSize;
				float maxDelay = std::max(1.f, delayCapSamples_ - 2.f);
				float s1L = readDelay(delayBufL_, clampf(d1 * ratio, 1.f, maxDelay));
				float s2L = readDelay(delayBufL_, clampf(d2 * ratio, 1.f, maxDelay));
				float s1R = readDelay(delayBufR_, clampf(d1 * ratio, 1.f, maxDelay));
				float s2R = readDelay(delayBufR_, clampf(d2 * ratio, 1.f, maxDelay));
				float shiftedL = (s1L * w1 + s2L * w2) / std::max(0.001f, w1 + w2);
				float shiftedR = (s1R * w1 + s2R * w2) / std::max(0.001f, w1 + w2);
				yL = xL * (1.f - balance) + shiftedL * balance;
				yR = xR * (1.f - balance) + shiftedR * balance;
				pitchPhase_ += (1.f - ratio) / std::max(1.f, grainSize);
				pitchPhase_ -= std::floor(pitchPhase_);
				if ((int) delayBufL_.size() > 1)
					delayWritePos_ = (delayWritePos_ + 1) % (int) delayBufL_.size();
			}
			break;
		}
		case FX_GrainShifter: {
			float speedNorm = clampf(edit1_, 0.f, 1.f);
			int interval = std::max(64, (int) std::round(jmapf(speedNorm, 0.f, 1.f, sr * 0.5f, sr * 0.02f)));
			grainInterval_ = interval;
			grainLen_ = std::max(32, std::min(std::max(32, interval - 1), interval / 2));
			float balance = clampf(edit2_, 0.f, 1.f);
			int grainSize = (int) grainBufL_.size();
			if (grainSize > 1) {
				grainBufL_[(size_t) grainWritePos_] = xL;
				grainBufR_[(size_t) grainWritePos_] = xR;
				if (grainCounter_ <= 0 || grainCounter_ >= grainInterval_) {
					grainCaptureStart_ = (grainWritePos_ - grainLen_ + grainSize) % grainSize;
					grainCounter_ = 0;
				}
				int posInGrain = grainCounter_ % std::max(1, grainLen_);
				float phase = (float) posInGrain / (float) std::max(1, grainLen_);
				float win = 0.5f - 0.5f * std::cos(phase * 2.f * kPi);
				float grainOutL = grainBufL_[(size_t) ((grainCaptureStart_ + posInGrain) % grainSize)] * win;
				float grainOutR = grainBufR_[(size_t) ((grainCaptureStart_ + posInGrain) % grainSize)] * win;
				yL = xL * (1.f - balance) + grainOutL * balance;
				yR = xR * (1.f - balance) + grainOutR * balance;
				grainWritePos_ = (grainWritePos_ + 1) % grainSize;
				grainCounter_++;
			}
			break;
		}
		case FX_TalkingMod: {
			double useSr = std::max(44100.0, sampleRate_);
			float form = clampf(edit1_, 0.f, 1.f) * 4.f;
			float offset = edit2_ - 0.5f; // -0.5..+0.5 frequency multiplier offset
			static const float vowels[5][3] = {
				{800.f, 1150.f, 2900.f},
				{400.f, 1700.f, 2600.f},
				{350.f, 2200.f, 2800.f},
				{450.f, 800.f, 2830.f},
				{325.f, 700.f, 2530.f}};
			int i0 = (int) std::floor(form);
			if (i0 < 0)
				i0 = 0;
			if (i0 > 4)
				i0 = 4;
			int i1 = std::min(4, i0 + 1);
			float t = form - (float) i0;
			if (t < 0.f)
				t = 0.f;
			if (t > 1.f)
				t = 1.f;
			float scale = 1.f + offset;
			float f1 = (vowels[i0][0] + (vowels[i1][0] - vowels[i0][0]) * t) * scale;
			float f2 = (vowels[i0][1] + (vowels[i1][1] - vowels[i0][1]) * t) * scale;
			float f3 = (vowels[i0][2] + (vowels[i1][2] - vowels[i0][2]) * t) * scale;
			formantL_[0].setBandPass(useSr, clampf(f1, 80.f, 12000.f), 5.f);
			formantL_[1].setBandPass(useSr, clampf(f2, 80.f, 12000.f), 5.f);
			formantL_[2].setBandPass(useSr, clampf(f3, 80.f, 12000.f), 5.f);
			formantR_[0].setBandPass(useSr, clampf(f1, 80.f, 12000.f), 5.f);
			formantR_[1].setBandPass(useSr, clampf(f2, 80.f, 12000.f), 5.f);
			formantR_[2].setBandPass(useSr, clampf(f3, 80.f, 12000.f), 5.f);
			float sumL = formantL_[0].process(xL) + formantL_[1].process(xL) + formantL_[2].process(xL);
			float sumR = formantR_[0].process(xR) + formantR_[1].process(xR) + formantR_[2].process(xR);
			yL = clampf(std::tanh(sumL * 1.2f), -1.2f, 1.2f);
			yR = clampf(std::tanh(sumR * 1.2f), -1.2f, 1.2f);
			break;
		}
		case FX_Stutter: {
			// Continuous capture-and-repeat (Crossfire design): capture a
			// slice of Division beats, repeat it for Length beats, then
			// capture a new slice. Amount blends repeat against dry.
			float secPerBeat = 60.f / std::max(1.0, bpm_);
			int divIdx = clampi((int) std::round(clampf(edit1_, 0.f, 1.f) * 3.f), 0, 3);
			float divBeats = 0.25f * std::pow(0.5f, (float) divIdx);
			float lenBeats = 0.25f * std::pow(16.f, clampf(edit2_, 0.f, 1.f));
			float amount = clampf(edit3_, 0.f, 1.f);
			int sliceSamples = std::max(1, (int) std::round(divBeats * secPerBeat * sr));
			int lengthSamples = std::max(1, (int) std::round(lenBeats * secPerBeat * sr));
			int bufSize = (int) stutterBufL_.size();
			if (bufSize > 1) {
				stutterBufL_[(size_t) stutterWritePos_] = xL;
				stutterBufR_[(size_t) stutterWritePos_] = xR;
				if (stutterCapturePending_ || stutterCounter_ >= lengthSamples) {
					stutterCaptureLen_ = std::min(sliceSamples, bufSize);
					stutterCaptureStart_ = (stutterWritePos_ - stutterCaptureLen_ + 1 + bufSize) % bufSize;
					stutterCounter_ = 0;
					stutterHasCapture_ = true;
					stutterCapturePending_ = false;
				}
				if (stutterHasCapture_) {
					int pos = stutterCounter_ % std::max(1, stutterCaptureLen_);
					int idx = (stutterCaptureStart_ + pos) % bufSize;
					yL = xL * (1.f - amount) + stutterBufL_[(size_t) idx] * amount;
					yR = xR * (1.f - amount) + stutterBufR_[(size_t) idx] * amount;
				}
				stutterWritePos_ = (stutterWritePos_ + 1) % bufSize;
				stutterCounter_++;
			}
			break;
		}
		case FX_Reverse: {
			// Continuous reversed-window playback (Crossfire design).
			// Buffer-based: whole captured window reversed in a loop.
			// Granular: 16 reversed grains from the window in shuffled order.
			static const float lenBeatsTable[9] = {1.f / 16.f, 1.f / 8.f, 1.f / 4.f, 3.f / 8.f, 1.f / 2.f, 3.f / 4.f, 1.f, 2.f, 4.f};
			float secPerBeat = 60.f / std::max(1.0, bpm_);
			int lenIdx = clampi((int) std::round(clampf(edit1_, 0.f, 1.f) * 8.f), 0, 8);
			int cycleSamples = std::max(1, (int) std::round(lenBeatsTable[lenIdx] * secPerBeat * sr));
			bool granular = edit2_ >= 0.5f;
			int bufSize = (int) reverseBufL_.size();
			if (bufSize > 1) {
				reverseBufL_[(size_t) reverseWritePos_] = xL;
				reverseBufR_[(size_t) reverseWritePos_] = xR;
				if (reverseCapturePending_ || reverseCycleCounter_ >= reverseCycleLen_) {
					int capLen = std::min(cycleSamples, bufSize);
					int start = (reverseWritePos_ - capLen + 1 + bufSize) % bufSize;
					for (int i = 0; i < capLen; i++) {
						int src = (start + i) % bufSize;
						reverseSnapL_[(size_t) i] = reverseBufL_[(size_t) src];
						reverseSnapR_[(size_t) i] = reverseBufR_[(size_t) src];
					}
					reverseCycleLen_ = capLen;
					reverseCycleCounter_ = 0;
					reverseCapturePending_ = false;
					if (granular) {
						for (int i = 0; i < 16; i++)
							reverseGrainOrder_[i] = i;
						for (int i = 15; i > 0; i--) {
							reverseRng_ = reverseRng_ * 1664525u + 1013904223u;
							int j = (int) ((reverseRng_ & 0x00FFFFFFu) % (uint32_t) (i + 1));
							int tmp = reverseGrainOrder_[i];
							reverseGrainOrder_[i] = reverseGrainOrder_[j];
							reverseGrainOrder_[j] = tmp;
						}
					}
				}
				int pos = reverseCycleCounter_;
				if (pos < reverseCycleLen_) {
					if (!granular) {
						int idx = reverseCycleLen_ - 1 - pos;
						yL = reverseSnapL_[(size_t) idx];
						yR = reverseSnapR_[(size_t) idx];
					}
					else {
						int grainLen = std::max(1, reverseCycleLen_ / 16);
						int grainIndex = reverseGrainOrder_[std::min(15, pos / grainLen)];
						int posInGrain = pos % grainLen;
						int srcIdx = grainIndex * grainLen + (grainLen - 1 - posInGrain);
						if (srcIdx >= reverseCycleLen_)
							srcIdx = reverseCycleLen_ - 1;
						float phase = (float) posInGrain / (float) std::max(1, grainLen);
						float win = 0.5f - 0.5f * std::cos(phase * 2.f * kPi);
						yL = reverseSnapL_[(size_t) srcIdx] * win;
						yR = reverseSnapR_[(size_t) srcIdx] * win;
					}
				}
				reverseWritePos_ = (reverseWritePos_ + 1) % bufSize;
				reverseCycleCounter_++;
			}
			break;
		}
		default:
			break;
	}

	outL = sanitizef(yL) * 5.f;
	outR = sanitizef(yR) * 5.f;
}

} // namespace efxrack
