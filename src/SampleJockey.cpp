#include "plugin.hpp"
#include "SampleDecoder.hpp"
#include "FxRackPort.hpp"
#include <osdialog.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <mutex>

static float sanitizef(float x) {
	return std::isfinite(x) ? x : 0.f;
}
static float clampf(float x, float lo, float hi) {
	return x < lo ? lo : (x > hi ? hi : x);
}
static int clampi(int v, int lo, int hi) {
	return v < lo ? lo : (v > hi ? hi : v);
}
static float dbToLinear(float db) {
	return db <= -90.f ? 0.f : std::pow(10.f, db / 20.f);
}

// ---------------- Quantities (FD16 copies) ----------------

struct GainDbParamQuantity : ParamQuantity {
	float getDisplayValue() override {
		return getValue();
	}
	void setDisplayValue(float displayValue) override {
		setValue(clamp(sanitizef(displayValue), getMinValue(), getMaxValue()));
	}
	std::string getUnit() override {
		return " dB";
	}
	std::string getDisplayValueString() override {
		float v = getValue();
		if (v <= getMinValue() + 0.01f)
			return "-inf";
		return string::f("%.1f", v);
	}
};

struct PanParamQuantity : ParamQuantity {
	std::string getDisplayValueString() override {
		float v = clampf(sanitizef(getValue()), -1.f, 1.f);
		int pct = (int) std::round(std::fabs(v) * 100.f);
		if (pct <= 0)
			return "Center";
		if (v < 0.f)
			return string::f("%d%% left", pct);
		return string::f("%d%% right", pct);
	}
};

struct SemitonesQuantity : ParamQuantity {
	std::string getDisplayValueString() override {
		int v = clampi((int) std::round(sanitizef(getValue())), -24, 24);
		return string::f("%d semitones", v);
	}
};

struct GroupCrossfaderQuantity : ParamQuantity {
	float getDisplayValue() override {
		return clampf(sanitizef(getValue()), 0.f, 1.f) * 100.f;
	}
	std::string getDisplayValueString() override {
		float p = clampf(sanitizef(getValue()), 0.f, 1.f);
		if (p == 0.5f)
			return "50% A-to-B, silence at centre";
		return string::f("%d%% A-to-B", (int) std::lround(p * 100.f));
	}
	void setDisplayValue(float displayValue) override {
		setValue(clampf(sanitizef(displayValue) / 100.f, 0.f, 1.f));
	}
};

// ---------------- Module ----------------

struct SampleJockey : Module {
	static constexpr int SLOTS = 16;
	static constexpr int PROCS = 3;

	enum SlotParam { SLOT_LEVEL = 0, SLOT_PAN, SLOT_PARAM_COUNT };
	enum FxEditorParam { FX_TYPE = 0, FX_MIX, FX_EDIT1, FX_EDIT2, FX_EDIT3, FX_EDITOR_COUNT };
	enum EditorParam {
		SLOT_SELECT_PARAM = SLOTS * SLOT_PARAM_COUNT,
		SLOT_PITCH_PARAM,
		SLOT_PLAY_MODE_PARAM,
		FX_EDITOR_BASE,
	};
	enum GroupParam {
		GROUP_A_LEVEL_PARAM = FX_EDITOR_BASE + PROCS * FX_EDITOR_COUNT,
		GROUP_B_LEVEL_PARAM,
		GROUP_CROSSFADER_PARAM,
		GROUP_CROSSFADER_CV_MODE_PARAM,
		GROUP_CROSSFADER_CV_AMOUNT_PARAM,
		TEMPO_CLOCK_DIVISION_PARAM,
	};
	enum MasterParam {
		MASTER_LEVEL_PARAM = TEMPO_CLOCK_DIVISION_PARAM + 1,
		MASTER_MUTE_PARAM,
		MASTER_PROTECTION_PARAM,
		PARAMS_LEN
	};

	static constexpr int fxEditorParamId(int p, int e) {
		return FX_EDITOR_BASE + p * FX_EDITOR_COUNT + e;
	}
	static constexpr int slotParamId(int s, int p) {
		return s * SLOT_PARAM_COUNT + p;
	}

	enum SlotInputId { SLOT_TRIGGER_IN = 0, SLOT_AUDIO_IN, SLOT_CV1_IN, SLOT_CV2_IN, SLOT_CV3_IN, SLOT_PITCH_CV_IN, SLOT_INPUT_COUNT };
	enum GroupInputId {
		GROUP_CROSSFADER_CV_INPUT = SLOTS * SLOT_INPUT_COUNT,
		TEMPO_CLOCK_INPUT,
		INPUTS_LEN
	};
	static constexpr int slotInputId(int s, int i) {
		return s * SLOT_INPUT_COUNT + i;
	}

	enum OutputId {
		GROUP_A_LEFT_OUTPUT = 0,
		GROUP_B_LEFT_OUTPUT,
		GROUP_A_RIGHT_OUTPUT,
		GROUP_B_RIGHT_OUTPUT,
		MASTER_LEFT_OUTPUT,
		MASTER_RIGHT_OUTPUT,
		OUTPUTS_LEN
	};
	enum LightId { LIGHTS_LEN };

	static const char* fxTypeName(int selector) {
		static const char* names[19] = {
			"Off", "Chorus/Flanger", "Phaser", "Ring Modulator", "Compressor",
			"Decimator", "EQ", "Low Pass Filter", "High Pass Filter", "Reverb",
			"Modulation Delay", "Grain Shifter", "Talking Modulator", "Pitch Shifter",
			"Distortion", "BPM Sync Delay", "Short Delay", "Stutter", "Reverse"};
		return names[clampi(selector, 0, 18)];
	}

	struct StoredFx {
		int type = 0;
		float mix = 0.5f;
		float edit1 = 64.f / 127.f;
		float edit2 = 64.f / 127.f;
		float edit3 = 0.5f;
	};

	StoredFx storedFx[SLOTS][PROCS];
	int storedPitch[SLOTS] = {};
	int storedPlayMode[SLOTS] = {};
	int selectedSlot = 0;

	double quantitySampleRate() const {
		return (APP && APP->engine) ? (double) APP->engine->getSampleRate() : 44100.0;
	}

	// Dynamic per-type Edit quantity implementing the locked Edit Quantity Table.
	struct EditQuantity : ParamQuantity {
		int processor() const {
			int rel = paramId - FX_EDITOR_BASE;
			return clampi(rel / FX_EDITOR_COUNT, 0, 2);
		}
		int editIndex() const {
			int rel = paramId - FX_EDITOR_BASE;
			return clampi((rel % FX_EDITOR_COUNT) - 2, 0, 2);
		}
		float pos() {
			return clampf(sanitizef(getValue()), 0.f, 1.f);
		}
		int selector() const {
			auto* m = dynamic_cast<SampleJockey*>(module);
			if (!m)
				return 0;
			std::lock_guard<std::recursive_mutex> lock(m->dataMutex);
			int slot = clampi(m->selectedSlot, 0, 15);
			return clampi(m->storedFx[slot][processor()].type, 0, 18);
		}
		bool canonical() const {
			int sel = selector();
			return sel == 0 || (editIndex() == 2 && sel != 17);
		}
		static float lerp(float p, float lo, float hi) {
			return lo + clampf(p, 0.f, 1.f) * (hi - lo);
		}
		static std::string pct(float p) {
			return string::f("%d%%", (int) std::lround(clampf(p, 0.f, 1.f) * 100.f));
		}
		double sampleRate() const {
			auto* m = dynamic_cast<SampleJockey*>(module);
			return m ? m->quantitySampleRate() : 44100.0;
		}
		float shortDelayMs(float p) const {
			double sr = sampleRate();
			if (!(sr > 0.0))
				sr = 44100.0;
			double samples = 10.0 + (double) p * (0.2 * sr - 10.0);
			return (float) (samples / sr * 1000.0);
		}
		std::string getDisplayValueString() override {
			float p = pos();
			int e = editIndex();
			if (canonical())
				return string::f("%d", (int) std::lround(p * 127.f));
			int port = selector() - 1;
			switch (port) {
				case efxrack::FX_ChorusFlanger:
					return e == 0 ? string::f("%.1f Hz", (double) lerp(p, 0.1f, 5.f)) : pct(p);
				case efxrack::FX_Phaser:
					return e == 0 ? string::f("%.1f Hz", (double) lerp(p, 0.1f, 10.f)) : pct(p);
				case efxrack::FX_RingMod:
					return e == 0 ? string::f("%d Hz", (int) std::lround(lerp(p, 20.f, 2000.f))) : pct(p);
				case efxrack::FX_Compressor: {
					if (e == 0) {
						float thr = -40.f * p;
						if (std::fabs(thr) < 0.05f)
							thr = 0.f;
						return string::f("%.1f dB, %.1f:1", (double) thr, (double) lerp(p, 1.2f, 8.f));
					}
					return string::f("%.1f ms", (double) lerp(p, 1.f, 100.f));
				}
				case efxrack::FX_Decimator:
					if (e == 0)
						return string::f("%d samples", (int) std::lround(1.f + 63.f * p));
					return string::f("%d bits", (int) std::lround(16.f - 13.f * p));
				case efxrack::FX_Eq:
					return string::f("%d dB", (int) std::lround(lerp(p, -18.f, 18.f)));
				case efxrack::FX_Lpf:
					if (e == 0)
						return string::f("%d Hz", (int) std::lround(lerp(p, 40.f, 18000.f)));
					return string::f("Q %.1f", (double) lerp(p, 0.3f, 12.f));
				case efxrack::FX_Hpf:
					if (e == 0)
						return string::f("%d Hz", (int) std::lround(lerp(p, 20.f, 12000.f)));
					return string::f("Q %.1f", (double) lerp(p, 0.3f, 12.f));
				case efxrack::FX_Reverb:
					return pct(p);
				case efxrack::FX_ModDelay:
				case efxrack::FX_BpmSyncDelay:
					if (e == 0)
						return std::string(efxrack::tempoSyncLabel(efxrack::tempoSyncStepIndex(p)));
					return pct(p);
				case efxrack::FX_GrainShifter:
					if (e == 0)
						return string::f("%d ms", (int) std::lround(500.f - 480.f * p));
					return pct(p);
				case efxrack::FX_TalkingMod: {
					if (e == 0) {
						static const char letters[5] = {'A', 'E', 'I', 'O', 'U'};
						int v = efxrack::formantVowelIndex(p);
						return string::f("%c %d", letters[clampi(v, 0, 4)], (int) std::lround(p * 127.f));
					}
					return string::f("%d%%", (int) std::lround((p - 0.5f) * 100.f));
				}
				case efxrack::FX_PitchShifter:
					if (e == 0)
						return string::f("%d cents", (int) std::lround(lerp(p, -2400.f, 2400.f)));
					return pct(p);
				case efxrack::FX_Distortion:
					if (e == 0)
						return string::f("×%.1f", (double) lerp(p, 1.f, 20.f));
					return string::f("%d%%", (int) std::lround(p * 120.f));
				case efxrack::FX_ShortDelay: {
					if (e == 0) {
						float ms = shortDelayMs(p);
						if (ms < 10.f)
							return string::f("%.1f ms", (double) ms);
						return string::f("%d ms", (int) std::lround(ms));
					}
					return pct(p);
				}
				case efxrack::FX_Stutter: {
					if (e == 0) {
						static const char* labels[4] = {"1/4", "1/8", "1/16", "1/32"};
						int idx = clampi((int) std::lround(p * 3.f), 0, 3);
						return string::f("%s beat", labels[idx]);
					}
					if (e == 1)
						return string::f("%.2f beats", (double) (0.25f * std::pow(16.f, p)));
					return pct(p);
				}
				case efxrack::FX_Reverse: {
					if (e == 0) {
						static const char* labels[9] = {"1/16", "1/8", "1/4", "3/8", "1/2", "3/4", "1", "2", "4"};
						int idx = clampi((int) std::lround(p * 8.f), 0, 8);
						return string::f("%s %s", labels[idx], idx >= 7 ? "beats" : "beat");
					}
					if (e == 1)
						return p < 0.5f ? "Buffer-based" : "Granular";
					return string::f("%d", (int) std::lround(p * 127.f));
				}
				default:
					return string::f("%d", (int) std::lround(p * 127.f));
			}
		}
		float getDisplayValue() override {
			float p = pos();
			int e = editIndex();
			if (canonical())
				return (float) std::lround(p * 127.f);
			int port = selector() - 1;
			switch (port) {
				case efxrack::FX_ChorusFlanger:
					return e == 0 ? lerp(p, 0.1f, 5.f) : p * 100.f;
				case efxrack::FX_Phaser:
					return e == 0 ? lerp(p, 0.1f, 10.f) : p * 100.f;
				case efxrack::FX_RingMod:
					return e == 0 ? lerp(p, 20.f, 2000.f) : p * 100.f;
				case efxrack::FX_Compressor:
					return e == 0 ? -40.f * p : lerp(p, 1.f, 100.f);
				case efxrack::FX_Decimator:
					return e == 0 ? 1.f + 63.f * p : 16.f - 13.f * p;
				case efxrack::FX_Eq:
					return lerp(p, -18.f, 18.f);
				case efxrack::FX_Lpf:
					return e == 0 ? lerp(p, 40.f, 18000.f) : lerp(p, 0.3f, 12.f);
				case efxrack::FX_Hpf:
					return e == 0 ? lerp(p, 20.f, 12000.f) : lerp(p, 0.3f, 12.f);
				case efxrack::FX_Reverb:
					return p * 100.f;
				case efxrack::FX_ModDelay:
				case efxrack::FX_BpmSyncDelay:
					return e == 0 ? (float) efxrack::tempoSyncStepIndex(p) : p * 100.f;
				case efxrack::FX_GrainShifter:
					return e == 0 ? 500.f - 480.f * p : p * 100.f;
				case efxrack::FX_TalkingMod:
					return e == 0 ? (float) std::lround(p * 127.f) : (p - 0.5f) * 100.f;
				case efxrack::FX_PitchShifter:
					return e == 0 ? lerp(p, -2400.f, 2400.f) : p * 100.f;
				case efxrack::FX_Distortion:
					return e == 0 ? lerp(p, 1.f, 20.f) : p * 120.f;
				case efxrack::FX_ShortDelay:
					return e == 0 ? shortDelayMs(p) : p * 100.f;
				case efxrack::FX_Stutter:
					if (e == 0)
						return (float) std::lround(p * 3.f);
					if (e == 1)
						return 0.25f * std::pow(16.f, p);
					return p * 100.f;
				case efxrack::FX_Reverse:
					if (e == 0)
						return (float) std::lround(p * 8.f);
					if (e == 1)
						return p < 0.5f ? 0.f : 1.f;
					return (float) std::lround(p * 127.f);
				default:
					return (float) std::lround(p * 127.f);
			}
		}
		void setDisplayValue(float displayValue) override {
			float v = sanitizef(displayValue);
			int e = editIndex();
			if (canonical()) {
				setValue(clampf(v / 127.f, 0.f, 1.f));
				return;
			}
			int port = selector() - 1;
			auto inv = [&](float lo, float hi) {
				setValue(clampf((v - lo) / (hi - lo), 0.f, 1.f));
			};
			switch (port) {
				case efxrack::FX_ChorusFlanger:
					if (e == 0) inv(0.1f, 5.f); else setValue(clampf(v / 100.f, 0.f, 1.f));
					return;
				case efxrack::FX_Phaser:
					if (e == 0) inv(0.1f, 10.f); else setValue(clampf(v / 100.f, 0.f, 1.f));
					return;
				case efxrack::FX_RingMod:
					if (e == 0) inv(20.f, 2000.f); else setValue(clampf(v / 100.f, 0.f, 1.f));
					return;
				case efxrack::FX_Compressor:
					if (e == 0) setValue(clampf(-v / 40.f, 0.f, 1.f)); else inv(1.f, 100.f);
					return;
				case efxrack::FX_Decimator:
					if (e == 0) setValue(clampf((v - 1.f) / 63.f, 0.f, 1.f)); else setValue(clampf((16.f - v) / 13.f, 0.f, 1.f));
					return;
				case efxrack::FX_Eq:
					inv(-18.f, 18.f);
					return;
				case efxrack::FX_Lpf:
					if (e == 0) inv(40.f, 18000.f); else inv(0.3f, 12.f);
					return;
				case efxrack::FX_Hpf:
					if (e == 0) inv(20.f, 12000.f); else inv(0.3f, 12.f);
					return;
				case efxrack::FX_Reverb:
					setValue(clampf(v / 100.f, 0.f, 1.f));
					return;
				case efxrack::FX_ModDelay:
				case efxrack::FX_BpmSyncDelay:
					if (e == 0) setValue(clampf(v / 9.f, 0.f, 1.f)); else setValue(clampf(v / 100.f, 0.f, 1.f));
					return;
				case efxrack::FX_GrainShifter:
					if (e == 0) setValue(clampf((500.f - v) / 480.f, 0.f, 1.f)); else setValue(clampf(v / 100.f, 0.f, 1.f));
					return;
				case efxrack::FX_TalkingMod:
					if (e == 0) setValue(clampf(v / 127.f, 0.f, 1.f)); else setValue(clampf(v / 100.f + 0.5f, 0.f, 1.f));
					return;
				case efxrack::FX_PitchShifter:
					if (e == 0) inv(-2400.f, 2400.f); else setValue(clampf(v / 100.f, 0.f, 1.f));
					return;
				case efxrack::FX_Distortion:
					if (e == 0) inv(1.f, 20.f); else setValue(clampf(v / 120.f, 0.f, 1.f));
					return;
				case efxrack::FX_ShortDelay: {
					if (e == 0) {
						double sr = sampleRate();
						if (!(sr > 0.0))
							sr = 44100.0;
						double samples = (double) v * 0.001 * sr;
						double denom = 0.2 * sr - 10.0;
						setValue(denom > 0.0 ? clampf((float) ((samples - 10.0) / denom), 0.f, 1.f) : 0.f);
					}
					else {
						setValue(clampf(v / 100.f, 0.f, 1.f));
					}
					return;
				}
				case efxrack::FX_Stutter:
					if (e == 0) setValue(clampf(v / 3.f, 0.f, 1.f));
					else if (e == 1) setValue(clampf(std::log(clampf(v, 0.25f, 4.f) / 0.25f) / std::log(16.f), 0.f, 1.f));
					else setValue(clampf(v / 100.f, 0.f, 1.f));
					return;
				case efxrack::FX_Reverse:
					if (e == 0) setValue(clampf(v / 8.f, 0.f, 1.f));
					else if (e == 1) setValue(v >= 0.5f ? 1.f : 0.f);
					else setValue(clampf(v / 127.f, 0.f, 1.f));
					return;
				default:
					setValue(clampf(v / 127.f, 0.f, 1.f));
					return;
			}
		}
	};

	// Runtime and stored state
	std::shared_ptr<DecodedSample> sampleBuffers[SLOTS];
	std::string samplePaths[SLOTS];

	struct SlotRuntime {
		double position = 0.0;
		bool playing = false;
		bool loopOn = false;
		bool sampleGatePrev = false;
		bool prevGateLevel = false;
		dsp::SchmittTrigger trigger;
		// Stops playback. prevGateLevel is intentionally left alone here so
		// load/mode-change stops do not produce a spurious Gate retrigger;
		// resetAll() (patch load / module reset) clears it with the trigger.
		void stop() {
			position = 0.0;
			playing = false;
			loopOn = false;
			sampleGatePrev = false;
		}
		void resetAll() {
			stop();
			prevGateLevel = false;
			trigger.reset();
		}
	};
	SlotRuntime runtime[SLOTS];

	efxrack::FxProcessor processors[SLOTS][PROCS];
	int preparedPort[SLOTS][PROCS];
	bool pendingPrepare[SLOTS][PROCS];
	int appliedSelector[SLOTS][PROCS];

	// Editor sync trackers
	int lastSelectedSlot = -1;
	int lastPitch = std::numeric_limits<int>::min();
	int lastPlayMode = -1;
	int lastFxType[PROCS] = {-1, -1, -1};
	float lastFxMix[PROCS] = {-1.f, -1.f, -1.f};
	float lastFxEdit1[PROCS] = {-1.f, -1.f, -1.f};
	float lastFxEdit2[PROCS] = {-1.f, -1.f, -1.f};
	float lastFxEdit3[PROCS] = {-1.f, -1.f, -1.f};

	int curve = 0;
	int panLaw = 0;
	float groupXfadeSmooth = 0.f;
	float masterGainSmooth = 1.f;

	struct SourceState {
		bool hasEdge = false;
		bool valid = false;
		double lastEdgeTime = 0.0;
		double lastInterval = 0.0;
		double heldBpm = 120.0;
		bool validNow(double now) const {
			return valid && lastInterval > 0.0 && (now - lastEdgeTime) <= 2.0 * lastInterval;
		}
		void clear() {
			hasEdge = false;
			valid = false;
			lastEdgeTime = 0.0;
			lastInterval = 0.0;
			heldBpm = 120.0;
		}
	};
	SourceState tempoSource;
	int lastTempoDivision = -1;
	dsp::SchmittTrigger tempoTrigger;
	double time = 0.0;

	std::string transientText;
	bool transientActive = false;
	std::recursive_mutex dataMutex;

	SampleJockey() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);

		for (int s = 0; s < SLOTS; s++) {
			int n = s + 1;
			configParam<GainDbParamQuantity>(slotParamId(s, SLOT_LEVEL), -90.f, 90.f, 0.f, string::f("Slot %d Level", n));
			configParam<PanParamQuantity>(slotParamId(s, SLOT_PAN), -1.f, 1.f, 0.f, string::f("Slot %d Pan", n));
			configInput(slotInputId(s, SLOT_TRIGGER_IN), string::f("Slot %d Trigger Input", n));
			configInput(slotInputId(s, SLOT_AUDIO_IN), string::f("Slot %d Audio Input", n));
			configInput(slotInputId(s, SLOT_CV1_IN), string::f("Slot %d CV 1 Input", n));
			configInput(slotInputId(s, SLOT_CV2_IN), string::f("Slot %d CV 2 Input", n));
			configInput(slotInputId(s, SLOT_CV3_IN), string::f("Slot %d CV 3 Input", n));
			configInput(slotInputId(s, SLOT_PITCH_CV_IN), string::f("Slot %d Pitch CV Input", n));
		}

		configSwitch(SLOT_SELECT_PARAM, 0.f, 15.f, 0.f, "Selected Slot",
			{"Slot 1", "Slot 2", "Slot 3", "Slot 4", "Slot 5", "Slot 6", "Slot 7", "Slot 8", "Slot 9", "Slot 10", "Slot 11", "Slot 12", "Slot 13", "Slot 14", "Slot 15", "Slot 16"});
		paramQuantities[SLOT_SELECT_PARAM]->snapEnabled = true;
		configParam<SemitonesQuantity>(SLOT_PITCH_PARAM, -24.f, 24.f, 0.f, "Slot Pitch");
		paramQuantities[SLOT_PITCH_PARAM]->snapEnabled = true;
		configSwitch(SLOT_PLAY_MODE_PARAM, 0.f, 2.f, 0.f, "Slot Play Mode", {"One-shot", "Loop", "Gate"});
		paramQuantities[SLOT_PLAY_MODE_PARAM]->snapEnabled = true;

		float editDefault = 64.f / 127.f;
		for (int p = 0; p < PROCS; p++) {
			int n = p + 1;
			configSwitch(fxEditorParamId(p, FX_TYPE), 0.f, 18.f, 0.f, string::f("FX %d Type", n),
				{"Off", "Chorus/Flanger", "Phaser", "Ring Modulator", "Compressor", "Decimator", "EQ", "Low Pass Filter", "High Pass Filter", "Reverb", "Modulation Delay", "Grain Shifter", "Talking Modulator", "Pitch Shifter", "Distortion", "BPM Sync Delay", "Short Delay", "Stutter", "Reverse"});
			paramQuantities[fxEditorParamId(p, FX_TYPE)]->snapEnabled = true;
			configParam(fxEditorParamId(p, FX_MIX), 0.f, 1.f, 0.5f, string::f("FX %d Mix", n), "%", 0.f, 100.f);
			configParam<EditQuantity>(fxEditorParamId(p, FX_EDIT1), 0.f, 1.f, editDefault, string::f("FX %d Edit 1", n));
			configParam<EditQuantity>(fxEditorParamId(p, FX_EDIT2), 0.f, 1.f, editDefault, string::f("FX %d Edit 2", n));
			configParam<EditQuantity>(fxEditorParamId(p, FX_EDIT3), 0.f, 1.f, 0.5f, string::f("FX %d Edit 3", n));
		}

		configParam<GainDbParamQuantity>(GROUP_A_LEVEL_PARAM, -90.f, 90.f, 0.f, "Group A Level");
		configParam<GainDbParamQuantity>(GROUP_B_LEVEL_PARAM, -90.f, 90.f, 0.f, "Group B Level");
		configParam<GroupCrossfaderQuantity>(GROUP_CROSSFADER_PARAM, 0.f, 1.f, 0.f, "Group Crossfader");
		configSwitch(GROUP_CROSSFADER_CV_MODE_PARAM, 0.f, 2.f, 0.f, "Group Crossfader CV Mode", {"Off", "Attenuator", "Attenuverter"});
		configParam(GROUP_CROSSFADER_CV_AMOUNT_PARAM, 0.f, 1.f, 1.f, "Group Crossfader CV Amount", "%", 0.f, 100.f);
		configSwitch(TEMPO_CLOCK_DIVISION_PARAM, 0.f, 7.f, 3.f, "Tempo Clock Division", {"Quarter", "8ths", "8th triplet", "16ths", "16th triplet", "32nds", "32nd triplet", "64ths"});
		paramQuantities[TEMPO_CLOCK_DIVISION_PARAM]->snapEnabled = true;
		configParam<GainDbParamQuantity>(MASTER_LEVEL_PARAM, -90.f, 90.f, 0.f, "Master Level");
		configSwitch(MASTER_MUTE_PARAM, 0.f, 1.f, 0.f, "Master Mute", {"Off", "On"});
		configSwitch(MASTER_PROTECTION_PARAM, 0.f, 1.f, 1.f, "Master Output Protection", {"Off", "On"});

		configInput(GROUP_CROSSFADER_CV_INPUT, "Group Crossfader CV Input");
		configInput(TEMPO_CLOCK_INPUT, "Tempo Clock Input");

		configOutput(GROUP_A_LEFT_OUTPUT, "Group A Left Output");
		configOutput(GROUP_B_LEFT_OUTPUT, "Group B Left Output");
		configOutput(GROUP_A_RIGHT_OUTPUT, "Group A Right Output");
		configOutput(GROUP_B_RIGHT_OUTPUT, "Group B Right Output");
		configOutput(MASTER_LEFT_OUTPUT, "Master Left Output");
		configOutput(MASTER_RIGHT_OUTPUT, "Master Right Output");

		for (int s = 0; s < SLOTS; s++) {
			storedPitch[s] = 0;
			storedPlayMode[s] = 0;
			for (int p = 0; p < PROCS; p++) {
				storedFx[s][p] = StoredFx();
				processors[s][p].prepare(efxrack::FX_ChorusFlanger, 44100.0);
				preparedPort[s][p] = efxrack::FX_ChorusFlanger;
				pendingPrepare[s][p] = false;
				appliedSelector[s][p] = 0;
			}
		}
		initSmoothedToTargets();
	}

	float paramVal(int id) {
		return sanitizef(params[id].getValue());
	}
	float rawParam(int id) {
		return params[id].getValue();
	}
	int syncIntParam(int id, int tracker, int lo, int hi) {
		float v = rawParam(id);
		if (!std::isfinite(v))
			return tracker;
		return clampi((int) std::round(v), lo, hi);
	}
	float syncFloatParam(int id, float tracker, float lo, float hi) {
		float v = rawParam(id);
		if (!std::isfinite(v))
			return tracker;
		return clampf(v, lo, hi);
	}

	void stopSlotForModeChange(int s) {
		runtime[s].stop();
	}

	void syncEditorParams() {
		float selRaw = rawParam(SLOT_SELECT_PARAM);
		int sel = std::isfinite(selRaw) ? clampi((int) std::round(selRaw), 0, SLOTS - 1) : clampi(selectedSlot, 0, SLOTS - 1);
		if (sel != lastSelectedSlot) {
			selectedSlot = sel;
			params[SLOT_PITCH_PARAM].setValue((float) storedPitch[sel]);
			params[SLOT_PLAY_MODE_PARAM].setValue((float) storedPlayMode[sel]);
			for (int p = 0; p < PROCS; p++) {
				params[fxEditorParamId(p, FX_TYPE)].setValue((float) storedFx[sel][p].type);
				params[fxEditorParamId(p, FX_MIX)].setValue(storedFx[sel][p].mix);
				params[fxEditorParamId(p, FX_EDIT1)].setValue(storedFx[sel][p].edit1);
				params[fxEditorParamId(p, FX_EDIT2)].setValue(storedFx[sel][p].edit2);
				params[fxEditorParamId(p, FX_EDIT3)].setValue(storedFx[sel][p].edit3);
				lastFxType[p] = storedFx[sel][p].type;
				lastFxMix[p] = storedFx[sel][p].mix;
				lastFxEdit1[p] = storedFx[sel][p].edit1;
				lastFxEdit2[p] = storedFx[sel][p].edit2;
				lastFxEdit3[p] = storedFx[sel][p].edit3;
			}
			lastPitch = storedPitch[sel];
			lastPlayMode = storedPlayMode[sel];
			lastSelectedSlot = sel;
			transientActive = false;
			transientText.clear();
			return;
		}

		selectedSlot = sel;
		int pitch = syncIntParam(SLOT_PITCH_PARAM, lastPitch == std::numeric_limits<int>::min() ? storedPitch[sel] : lastPitch, -24, 24);
		if (pitch != lastPitch) {
			storedPitch[sel] = pitch;
			lastPitch = pitch;
		}
		int mode = syncIntParam(SLOT_PLAY_MODE_PARAM, lastPlayMode < 0 ? storedPlayMode[sel] : lastPlayMode, 0, 2);
		if (mode != lastPlayMode) {
			storedPlayMode[sel] = mode;
			lastPlayMode = mode;
			stopSlotForModeChange(sel);
		}
		for (int p = 0; p < PROCS; p++) {
			int type = syncIntParam(fxEditorParamId(p, FX_TYPE), lastFxType[p] < 0 ? storedFx[sel][p].type : lastFxType[p], 0, 18);
			if (type != lastFxType[p]) {
				if (type != storedFx[sel][p].type) {
					storedFx[sel][p].type = type;
					pendingPrepare[sel][p] = true;
				}
				lastFxType[p] = type;
			}
			float mix = syncFloatParam(fxEditorParamId(p, FX_MIX), lastFxMix[p] < 0.f ? storedFx[sel][p].mix : lastFxMix[p], 0.f, 1.f);
			if (mix != lastFxMix[p]) {
				storedFx[sel][p].mix = mix;
				lastFxMix[p] = mix;
			}
			float e1 = syncFloatParam(fxEditorParamId(p, FX_EDIT1), lastFxEdit1[p] < 0.f ? storedFx[sel][p].edit1 : lastFxEdit1[p], 0.f, 1.f);
			if (e1 != lastFxEdit1[p]) {
				storedFx[sel][p].edit1 = e1;
				lastFxEdit1[p] = e1;
			}
			float e2 = syncFloatParam(fxEditorParamId(p, FX_EDIT2), lastFxEdit2[p] < 0.f ? storedFx[sel][p].edit2 : lastFxEdit2[p], 0.f, 1.f);
			if (e2 != lastFxEdit2[p]) {
				storedFx[sel][p].edit2 = e2;
				lastFxEdit2[p] = e2;
			}
			float e3 = syncFloatParam(fxEditorParamId(p, FX_EDIT3), lastFxEdit3[p] < 0.f ? storedFx[sel][p].edit3 : lastFxEdit3[p], 0.f, 1.f);
			if (e3 != lastFxEdit3[p]) {
				storedFx[sel][p].edit3 = e3;
				lastFxEdit3[p] = e3;
			}
		}
	}

	void resetSyncTrackers() {
		lastSelectedSlot = -1;
		lastPitch = std::numeric_limits<int>::min();
		lastPlayMode = -1;
		for (int p = 0; p < PROCS; p++) {
			lastFxType[p] = -1;
			lastFxMix[p] = -1.f;
			lastFxEdit1[p] = -1.f;
			lastFxEdit2[p] = -1.f;
			lastFxEdit3[p] = -1.f;
		}
	}

	float groupCvContribution() {
		if (!inputs[GROUP_CROSSFADER_CV_INPUT].isConnected())
			return 0.f;
		int mode = clampi((int) std::round(paramVal(GROUP_CROSSFADER_CV_MODE_PARAM)), 0, 2);
		if (mode == 0)
			return 0.f;
		float raw = clampf(sanitizef(inputs[GROUP_CROSSFADER_CV_INPUT].getVoltage(0)) / 10.f, -1.f, 1.f);
		float scaled = raw * clampf(paramVal(GROUP_CROSSFADER_CV_AMOUNT_PARAM), 0.f, 1.f);
		return mode == 1 ? std::max(scaled, 0.f) : scaled;
	}

	float groupXfadeTarget() {
		return clampf(paramVal(GROUP_CROSSFADER_PARAM) + groupCvContribution(), 0.f, 1.f);
	}

	float masterGainTarget() {
		bool muted = paramVal(MASTER_MUTE_PARAM) > 0.5f;
		return muted ? 0.f : dbToLinear(paramVal(MASTER_LEVEL_PARAM));
	}

	void initSmoothedToTargets() {
		groupXfadeSmooth = groupXfadeTarget();
		masterGainSmooth = masterGainTarget();
	}

	float globalBpm() {
		// This SDK exposes no public transport BPM; the guard value is used
		// whenever no valid tempo-clock derivation is active (locked rule).
		return 120.f;
	}
	double effectiveBpm() {
		double bpm = tempoSource.validNow(time) ? tempoSource.heldBpm : (double) globalBpm();
		if (!std::isfinite(bpm) || bpm <= 0.0)
			bpm = 120.0;
		return clampf((float) bpm, 30.f, 300.f);
	}
	void updateTempoSource(bool edge) {
		if (!edge)
			return;
		if (tempoSource.hasEdge) {
			double interval = time - tempoSource.lastEdgeTime;
			if (interval > 0.0) {
				static const double ppb[8] = {1, 2, 3, 4, 6, 8, 12, 16};
				int div = clampi((int) std::round(paramVal(TEMPO_CLOCK_DIVISION_PARAM)), 0, 7);
				if (tempoSource.lastInterval > 0.0 && interval > 2.0 * tempoSource.lastInterval) {
					tempoSource.valid = false;
					tempoSource.lastInterval = 0.0;
				}
				else {
					tempoSource.lastInterval = interval;
					tempoSource.heldBpm = clampf((float) (60.0 / (interval * ppb[div])), 30.f, 300.f);
					tempoSource.valid = true;
				}
			}
		}
		tempoSource.lastEdgeTime = time;
		tempoSource.hasEdge = true;
	}
	void recomputeTempoFromDivision() {
		if (tempoSource.lastInterval > 0.0 && tempoSource.validNow(time)) {
			static const double ppb[8] = {1, 2, 3, 4, 6, 8, 12, 16};
			int div = clampi((int) std::round(paramVal(TEMPO_CLOCK_DIVISION_PARAM)), 0, 7);
			tempoSource.heldBpm = clampf((float) (60.0 / (tempoSource.lastInterval * ppb[div])), 30.f, 300.f);
		}
	}

	float curveGain(float d) {
		float dd = clampf(d, 0.f, 1.f);
		if (curve == 1)
			return std::sqrt(dd);
		if (curve == 2) {
			float t = clampf(dd / 0.25f, 0.f, 1.f);
			return t * t * (3.f - 2.f * t);
		}
		return dd;
	}

	void panGains(float p, float& Lg, float& Rg) {
		float pp = clampf(p, -1.f, 1.f);
		if (panLaw == 1) {
			float th = (pp + 1.f) * 3.14159265358979323846f * 0.25f;
			Lg = std::cos(th);
			Rg = std::sin(th);
		}
		else if (panLaw == 2) {
			float th = (pp + 1.f) * 3.14159265358979323846f * 0.25f;
			float c = std::cos(th), s = std::sin(th);
			Lg = c * c;
			Rg = s * s;
		}
		else {
			if (pp < 0.f) { Lg = 1.f; Rg = 1.f + pp; }
			else { Lg = 1.f - pp; Rg = 1.f; }
		}
	}

	static float cubicInterp(const std::vector<float>& d, double pos) {
		if (d.empty())
			return 0.f;
		if (!std::isfinite(pos) || pos < 0.0)
			pos = 0.0;
		if (pos > (double) d.size() - 1.0)
			pos = (double) d.size() - 1.0;
		int i1 = (int) std::floor(pos);
		int i0 = i1 - 1;
		int i2 = i1 + 1;
		int i3 = i1 + 2;
		auto at = [&](int i) -> float {
			if (i < 0) i = 0;
			if (i >= (int) d.size()) i = (int) d.size() - 1;
			return d[(std::size_t) i];
		};
		float x = (float) (pos - std::floor(pos));
		float a = at(i0), b = at(i1), c = at(i2), dd = at(i3);
		float c0 = b;
		float c1 = 0.5f * (c - a);
		float c2 = a - 2.5f * b + 2.f * c - 0.5f * dd;
		float c3 = 0.5f * (dd - a) + 1.5f * (b - c);
		return sanitizef(((c3 * x + c2) * x + c1) * x + c0);
	}

	void processPortPrepares() {
		std::lock_guard<std::recursive_mutex> lock(dataMutex);
		double sr = quantitySampleRate();
		for (int s = 0; s < SLOTS; s++) {
			for (int p = 0; p < PROCS; p++) {
				if (!pendingPrepare[s][p])
					continue;
				int sel = clampi(storedFx[s][p].type, 0, 18);
				int desired = sel == 0 ? efxrack::FX_ChorusFlanger : sel - 1;
				processors[s][p].prepare(desired, sr);
				preparedPort[s][p] = desired;
				appliedSelector[s][p] = sel;
				pendingPrepare[s][p] = false;
			}
		}
	}

	void onSampleRateChange(const SampleRateChangeEvent& e) override {
		(void) e;
		std::lock_guard<std::recursive_mutex> lock(dataMutex);
		for (int s = 0; s < SLOTS; s++)
			for (int p = 0; p < PROCS; p++)
				pendingPrepare[s][p] = true;
	}

	void clearProcessorTransients(bool markPreparedMissing) {
		for (int s = 0; s < SLOTS; s++) {
			for (int p = 0; p < PROCS; p++) {
				processors[s][p].reset();
				if (markPreparedMissing) {
					preparedPort[s][p] = -1;
					appliedSelector[s][p] = 0;
				}
				pendingPrepare[s][p] = true;
			}
		}
	}

	void processSlot(int s, const ProcessArgs& args, float& groupL, float& groupR) {
		SlotRuntime& rt = runtime[s];
		auto buf = sampleBuffers[s];

		float trigV = sanitizef(inputs[slotInputId(s, SLOT_TRIGGER_IN)].getVoltage(0));
		bool triggerEdge = rt.trigger.process(trigV);
		bool gateHighNow = trigV >= 1.f;
		bool gateLevelEdge = gateHighNow && !rt.prevGateLevel;
		rt.prevGateLevel = gateHighNow;
		if (triggerEdge) {
			for (int p = 0; p < PROCS; p++)
				processors[s][p].retrigger();
		}
		else if (gateLevelEdge && storedPlayMode[s] == 2) {
			// Gate-mode level rise (gate defines high at >=1 V) even when the
			// Schmitt trigger has not reset because the low stayed above 0 V.
			for (int p = 0; p < PROCS; p++)
				processors[s][p].retrigger();
		}

		bool live = inputs[slotInputId(s, SLOT_AUDIO_IN)].isConnected();
		float srcL = 0.f, srcR = 0.f;
		if (live) {
			float v = sanitizef(inputs[slotInputId(s, SLOT_AUDIO_IN)].getVoltage(0));
			srcL = srcR = v;
		}
		else {
			int mode = clampi(storedPlayMode[s], 0, 2);
			if (mode == 0) {
				if (triggerEdge && buf) {
					rt.position = 0.0;
					rt.playing = true;
				}
			}
			else if (mode == 1) {
				if (triggerEdge && buf) {
					if (rt.loopOn) {
						rt.loopOn = false;
						rt.playing = false;
						rt.position = 0.0;
					}
					else {
						rt.loopOn = true;
						rt.playing = true;
						rt.position = 0.0;
					}
				}
			}
			else {
				if (gateHighNow && !rt.sampleGatePrev && buf) {
					rt.position = 0.0;
					rt.playing = true;
				}
				if (!gateHighNow) {
					rt.playing = false;
					rt.position = 0.0;
				}
				rt.sampleGatePrev = gateHighNow;
			}

			if (buf && buf->loaded() && rt.playing) {
				float pcv = inputs[slotInputId(s, SLOT_PITCH_CV_IN)].isConnected() ? sanitizef(inputs[slotInputId(s, SLOT_PITCH_CV_IN)].getVoltage(0)) : 0.f;
				float semis = clampf((float) storedPitch[s] + pcv * 12.f, -48.f, 48.f);
				double engineSr = args.sampleRate > 0.0 ? args.sampleRate : 44100.0;
				double rate = ((double) buf->sampleRate / engineSr) * std::pow(2.0, (double) semis / 12.0);
				if (!std::isfinite(rate) || rate < 0.0)
					rate = 0.0;
				srcL = cubicInterp(buf->left, rt.position);
				srcR = cubicInterp(buf->right, rt.position);
				double frames = (double) buf->frames();
				double np = rt.position + rate;
				if (mode == 1 || mode == 2) {
					if (frames > 0.0) {
						np = std::fmod(np, frames);
						if (np < 0.0)
							np += frames;
					}
					rt.position = np;
				}
				else {
					if (np >= frames) {
						rt.playing = false;
						rt.position = 0.0;
					}
					else {
						rt.position = np;
					}
				}
			}
		}

		float sigL = srcL, sigR = srcR;
		for (int p = 0; p < PROCS; p++) {
			int sel = clampi(storedFx[s][p].type, 0, 18);
			int desiredPort = sel == 0 ? efxrack::FX_ChorusFlanger : sel - 1;
			float wetL = sigL, wetR = sigR;
			float e1 = clampf(storedFx[s][p].edit1, 0.f, 1.f);
			int cvInput = slotInputId(s, p == 0 ? SLOT_CV1_IN : (p == 1 ? SLOT_CV2_IN : SLOT_CV3_IN));
			if (inputs[cvInput].isConnected())
				e1 = clampf(e1 + sanitizef(inputs[cvInput].getVoltage(0)) / 10.f, 0.f, 1.f);
			float e2 = clampf(storedFx[s][p].edit2, 0.f, 1.f);
			float e3 = clampf(storedFx[s][p].edit3, 0.f, 1.f);
			// Ready tracks the prepared type only: after a sample-rate change the
			// same-type processor keeps running current edits at the old rate
			// until the UI drain reprepares it, per the locked prepare rules.
			bool ready = preparedPort[s][p] == desiredPort;
			if (sel != 0 && ready) {
				processors[s][p].setParams(desiredPort, e1, e2, e3);
				processors[s][p].processSample(sigL, sigR, wetL, wetR);
				appliedSelector[s][p] = sel;
			}
			else if (sel == 0 && ready) {
				appliedSelector[s][p] = 0;
			}
			else {
				int prevSel = clampi(appliedSelector[s][p], 0, 18);
				if (prevSel != 0 && preparedPort[s][p] == prevSel - 1) {
					// Previous type keeps running with current edits/CV until the
					// UI-thread prepare drain switches this processor over.
					processors[s][p].setParams(prevSel - 1, e1, e2, e3);
					processors[s][p].processSample(sigL, sigR, wetL, wetR);
				}
			}
			float mix = clampf(storedFx[s][p].mix, 0.f, 1.f);
			sigL = sanitizef(sigL * (1.f - mix) + wetL * mix);
			sigR = sanitizef(sigR * (1.f - mix) + wetR * mix);
		}

		float lvl = dbToLinear(paramVal(slotParamId(s, SLOT_LEVEL)));
		float pan = clampf(paramVal(slotParamId(s, SLOT_PAN)), -1.f, 1.f);
		float gl = 0.f, gr = 0.f;
		panGains(pan, gl, gr);
		groupL += sigL * lvl * gl;
		groupR += sigR * lvl * gr;
	}

	void process(const ProcessArgs& args) override {
		std::lock_guard<std::recursive_mutex> lock(dataMutex);
		time += (double) args.sampleTime;
		float smooth = clampf(args.sampleTime * 50.f, 0.f, 1.f);

		syncEditorParams();

		bool tempoConnected = inputs[TEMPO_CLOCK_INPUT].isConnected();
		bool tempoEdge = tempoTrigger.process(tempoConnected ? sanitizef(inputs[TEMPO_CLOCK_INPUT].getVoltage(0)) : 0.f);
		if (!tempoConnected)
			tempoSource.clear();
		else
			updateTempoSource(tempoEdge);
		int divNow = clampi((int) std::round(paramVal(TEMPO_CLOCK_DIVISION_PARAM)), 0, 7);
		if (divNow != lastTempoDivision) {
			if (lastTempoDivision >= 0)
				recomputeTempoFromDivision();
			lastTempoDivision = divNow;
		}
		double effBpm = clampf((float) effectiveBpm(), 30.f, 300.f);
		for (int s = 0; s < SLOTS; s++)
			for (int p = 0; p < PROCS; p++)
				processors[s][p].setTempo(effBpm);

		float busAL = 0.f, busAR = 0.f, busBL = 0.f, busBR = 0.f;
		for (int s = 0; s < SLOTS; s++) {
			if (s < 8)
				processSlot(s, args, busAL, busAR);
			else
				processSlot(s, args, busBL, busBR);
		}

		float gainA = dbToLinear(paramVal(GROUP_A_LEVEL_PARAM));
		float gainB = dbToLinear(paramVal(GROUP_B_LEVEL_PARAM));
		busAL *= gainA;
		busAR *= gainA;
		busBL *= gainB;
		busBR *= gainB;
		outputs[GROUP_A_LEFT_OUTPUT].setVoltage(sanitizef(busAL));
		outputs[GROUP_A_RIGHT_OUTPUT].setVoltage(sanitizef(busAR));
		outputs[GROUP_B_LEFT_OUTPUT].setVoltage(sanitizef(busBL));
		outputs[GROUP_B_RIGHT_OUTPUT].setVoltage(sanitizef(busBR));

		groupXfadeSmooth += (groupXfadeTarget() - groupXfadeSmooth) * smooth;
		float d = std::fabs(groupXfadeSmooth - 0.5f) * 2.f;
		float cg = curveGain(d);
		float mixA = groupXfadeSmooth < 0.5f ? cg : 0.f;
		float mixB = groupXfadeSmooth > 0.5f ? cg : 0.f;
		float masterL = busAL * mixA + busBL * mixB;
		float masterR = busAR * mixA + busBR * mixB;

		masterGainSmooth += (masterGainTarget() - masterGainSmooth) * smooth;
		masterL *= masterGainSmooth;
		masterR *= masterGainSmooth;
		if (paramVal(MASTER_PROTECTION_PARAM) > 0.5f) {
			masterL = 10.f * std::tanh(masterL / 10.f);
			masterR = 10.f * std::tanh(masterR / 10.f);
		}
		outputs[MASTER_LEFT_OUTPUT].setVoltage(sanitizef(masterL));
		outputs[MASTER_RIGHT_OUTPUT].setVoltage(sanitizef(masterR));
	}

	// ---------------- Sample storage / status ----------------

	static std::string basenameOf(const std::string& path) {
		std::size_t slash = path.find_last_of("/\\");
		if (slash == std::string::npos)
			return path;
		std::string name = path.substr(slash + 1);
		return name.empty() ? path : name;
	}
	static std::string truncateName(const std::string& name) {
		if (name.size() > 40)
			return name.substr(0, 37) + "...";
		return name;
	}
	static std::string formatRateKHz(std::int64_t sr) {
		if (sr % 1000 == 0)
			return string::f("%lld kHz", (long long) (sr / 1000));
		return string::f("%.1f kHz", (double) sr / 1000.0);
	}
	static std::string formatDuration(const DecodedSample& buf) {
		double secs = buf.sampleRate > 0 ? (double) buf.frames() / (double) buf.sampleRate : 0.0;
		return string::f("%.1f s", secs);
	}
	std::string fxSummaryLocked(int s) {
		return string::f("FX1 %s FX2 %s FX3 %s", fxTypeName(storedFx[s][0].type), fxTypeName(storedFx[s][1].type), fxTypeName(storedFx[s][2].type));
	}

	std::string getStatusText() {
		std::lock_guard<std::recursive_mutex> lock(dataMutex);
		if (transientActive && !transientText.empty())
			return transientText;
		int s = clampi(selectedSlot, 0, SLOTS - 1);
		auto buf = sampleBuffers[s];
		if (buf && buf->loaded()) {
			return string::f("Slot %02d: %s, %s, %s, %s | %s", s + 1, truncateName(buf->name).c_str(), formatDuration(*buf).c_str(), buf->channels == 2 ? "stereo" : "mono", formatRateKHz(buf->sampleRate).c_str(), fxSummaryLocked(s).c_str());
		}
		if (!samplePaths[s].empty()) {
			return string::f("Slot %02d: Missing sample: %s | %s", s + 1, truncateName(basenameOf(samplePaths[s])).c_str(), fxSummaryLocked(s).c_str());
		}
		return string::f("Slot %02d: No sample loaded | %s", s + 1, fxSummaryLocked(s).c_str());
	}

	std::string loadMenuLabel(int s) {
		std::lock_guard<std::recursive_mutex> lock(dataMutex);
		char prefix[32];
		std::snprintf(prefix, sizeof(prefix), "Slot %02d: ", s + 1);
		auto buf = sampleBuffers[s];
		if (buf && buf->loaded())
			return string::f("%s%s (replace...)", prefix, buf->name.c_str());
		if (!samplePaths[s].empty())
			return string::f("%s%s (missing...)", prefix, basenameOf(samplePaths[s]).c_str());
		return string::f("%sLoad sample...", prefix);
	}

	bool slotEmptyForClear(int s) {
		std::lock_guard<std::recursive_mutex> lock(dataMutex);
		bool loaded = sampleBuffers[s] && sampleBuffers[s]->loaded();
		return !loaded && samplePaths[s].empty();
	}

	void loadSampleFromDialog(int slot, const std::string& path) {
		if (slot < 0 || slot >= SLOTS)
			return;
		std::shared_ptr<DecodedSample> decoded;
		SampleDecodeFailure failure = SampleDecodeFailure::None;
		bool ok = decodeWavFile(path, decoded, failure);
		std::lock_guard<std::recursive_mutex> lock(dataMutex);
		if (!ok) {
			transientText = string::f("Load failed Slot %02d: %s", slot + 1, sampleDecodeFailureText(failure));
			transientActive = true;
			return;
		}
		sampleBuffers[slot] = decoded;
		samplePaths[slot] = decoded->path;
		runtime[slot].stop();
		transientText = string::f("Loaded Slot %02d: %s, %s, %s, %s", slot + 1, truncateName(decoded->name).c_str(), formatDuration(*decoded).c_str(), decoded->channels == 2 ? "stereo" : "mono", formatRateKHz(decoded->sampleRate).c_str());
		transientActive = true;
	}

	void clearSample(int slot) {
		if (slot < 0 || slot >= SLOTS)
			return;
		std::lock_guard<std::recursive_mutex> lock(dataMutex);
		sampleBuffers[slot].reset();
		samplePaths[slot].clear();
		runtime[slot].stop();
		transientText = string::f("Cleared Slot %02d", slot + 1);
		transientActive = true;
	}

	// ---------------- Reset / JSON ----------------

	void resetAllDefaults() {
		std::lock_guard<std::recursive_mutex> lock(dataMutex);
		Module::onReset();
		curve = 0;
		panLaw = 0;
		for (int s = 0; s < SLOTS; s++) {
			storedPitch[s] = 0;
			storedPlayMode[s] = 0;
			sampleBuffers[s].reset();
			samplePaths[s].clear();
			runtime[s].resetAll();
			for (int p = 0; p < PROCS; p++)
				storedFx[s][p] = StoredFx();
		}
		selectedSlot = 0;
		resetSyncTrackers();
		syncEditorParams();
		clearProcessorTransients(true);
		tempoSource.clear();
		tempoTrigger.reset();
		lastTempoDivision = -1;
		transientActive = false;
		transientText.clear();
		initSmoothedToTargets();
	}

	void onReset() override {
		resetAllDefaults();
	}

	json_t* dataToJson() override {
		std::lock_guard<std::recursive_mutex> lock(dataMutex);
		syncEditorParams();
		json_t* rootJ = json_object();
		json_object_set_new(rootJ, "curve", json_integer(curve));
		json_object_set_new(rootJ, "panLaw", json_integer(panLaw));

		json_t* pathsJ = json_array();
		json_t* pitchJ = json_array();
		json_t* modeJ = json_array();
		for (int s = 0; s < SLOTS; s++) {
			json_array_append_new(pathsJ, json_string(samplePaths[s].c_str()));
			json_array_append_new(pitchJ, json_integer(storedPitch[s]));
			json_array_append_new(modeJ, json_integer(storedPlayMode[s]));
		}
		json_object_set_new(rootJ, "samplePaths", pathsJ);
		json_object_set_new(rootJ, "slotPitch", pitchJ);
		json_object_set_new(rootJ, "slotPlayMode", modeJ);

		json_t* typeJ = json_array();
		json_t* mixJ = json_array();
		json_t* e1J = json_array();
		json_t* e2J = json_array();
		json_t* e3J = json_array();
		for (int s = 0; s < SLOTS; s++) {
			for (int p = 0; p < PROCS; p++) {
				json_array_append_new(typeJ, json_integer(storedFx[s][p].type));
				json_array_append_new(mixJ, json_real(storedFx[s][p].mix));
				json_array_append_new(e1J, json_real(storedFx[s][p].edit1));
				json_array_append_new(e2J, json_real(storedFx[s][p].edit2));
				json_array_append_new(e3J, json_real(storedFx[s][p].edit3));
			}
		}
		json_object_set_new(rootJ, "fxType", typeJ);
		json_object_set_new(rootJ, "fxMix", mixJ);
		json_object_set_new(rootJ, "fxEdit1", e1J);
		json_object_set_new(rootJ, "fxEdit2", e2J);
		json_object_set_new(rootJ, "fxEdit3", e3J);
		return rootJ;
	}

	void applyDataObject(json_t* rootJ) {
		auto getIntVal = [&](json_t* arr, int idx, int fallback, int lo, int hi) -> int {
			if (!arr || !json_is_array(arr))
				return fallback;
			json_t* v = json_array_get(arr, idx);
			if (!v || !json_is_number(v))
				return fallback;
			return clampi((int) std::round(json_number_value(v)), lo, hi);
		};
		auto getFloatVal = [&](json_t* arr, int idx, float fallback, float lo, float hi) -> float {
			if (!arr || !json_is_array(arr))
				return fallback;
			json_t* v = json_array_get(arr, idx);
			if (!v || !json_is_number(v))
				return fallback;
			return clampf(sanitizef((float) json_number_value(v)), lo, hi);
		};

		json_t* curveJ = json_object_get(rootJ, "curve");
		if (curveJ && json_is_number(curveJ))
			curve = clampi((int) std::round(json_number_value(curveJ)), 0, 2);
		json_t* panJ = json_object_get(rootJ, "panLaw");
		if (panJ && json_is_number(panJ))
			panLaw = clampi((int) std::round(json_number_value(panJ)), 0, 2);

		json_t* pathsJ = json_object_get(rootJ, "samplePaths");
		for (int s = 0; s < SLOTS; s++) {
			samplePaths[s].clear();
			if (pathsJ && json_is_array(pathsJ)) {
				json_t* v = json_array_get(pathsJ, s);
				if (v && json_is_string(v) && json_string_value(v))
					samplePaths[s] = json_string_value(v);
			}
		}
		json_t* pitchJ = json_object_get(rootJ, "slotPitch");
		json_t* modeJ = json_object_get(rootJ, "slotPlayMode");
		for (int s = 0; s < SLOTS; s++) {
			storedPitch[s] = getIntVal(pitchJ, s, 0, -24, 24);
			storedPlayMode[s] = getIntVal(modeJ, s, 0, 0, 2);
		}
		json_t* typeJ = json_object_get(rootJ, "fxType");
		json_t* mixJ = json_object_get(rootJ, "fxMix");
		json_t* e1J = json_object_get(rootJ, "fxEdit1");
		json_t* e2J = json_object_get(rootJ, "fxEdit2");
		json_t* e3J = json_object_get(rootJ, "fxEdit3");
		for (int s = 0; s < SLOTS; s++) {
			for (int p = 0; p < PROCS; p++) {
				int idx = s * PROCS + p;
				StoredFx dflt;
				storedFx[s][p].type = getIntVal(typeJ, idx, dflt.type, 0, 18);
				storedFx[s][p].mix = getFloatVal(mixJ, idx, dflt.mix, 0.f, 1.f);
				storedFx[s][p].edit1 = getFloatVal(e1J, idx, dflt.edit1, 0.f, 1.f);
				storedFx[s][p].edit2 = getFloatVal(e2J, idx, dflt.edit2, 0.f, 1.f);
				storedFx[s][p].edit3 = getFloatVal(e3J, idx, dflt.edit3, 0.f, 1.f);
			}
		}
	}

	void dataFromJson(json_t* rootJ) override {
		std::string paths[SLOTS];
		{
			std::lock_guard<std::recursive_mutex> lock(dataMutex);
			curve = 0;
			panLaw = 0;
			for (int s = 0; s < SLOTS; s++) {
				storedPitch[s] = 0;
				storedPlayMode[s] = 0;
				samplePaths[s].clear();
				for (int p = 0; p < PROCS; p++)
					storedFx[s][p] = StoredFx();
			}
			if (rootJ)
				applyDataObject(rootJ);
			selectedSlot = clampi((int) std::round(paramVal(SLOT_SELECT_PARAM)), 0, SLOTS - 1);
			resetSyncTrackers();
			syncEditorParams();
			tempoSource.clear();
			tempoTrigger.reset();
			lastTempoDivision = -1;
			transientActive = false;
			transientText.clear();
			for (int s = 0; s < SLOTS; s++)
				paths[s] = samplePaths[s];
		}

		// Decode outside the data lock so patch loads do not stall the
		// audio thread; swap the finished buffers in under lock below.
		std::shared_ptr<DecodedSample> decoded[SLOTS];
		for (int s = 0; s < SLOTS; s++) {
			if (!paths[s].empty()) {
				SampleDecodeFailure failure = SampleDecodeFailure::None;
				std::shared_ptr<DecodedSample> buf;
				if (decodeWavFile(paths[s], buf, failure) && buf)
					decoded[s] = buf;
			}
		}

		{
			std::lock_guard<std::recursive_mutex> lock(dataMutex);
			for (int s = 0; s < SLOTS; s++) {
				runtime[s].resetAll();
				sampleBuffers[s] = decoded[s];
			}
			clearProcessorTransients(true);
			initSmoothedToTargets();
		}
	}
};

// ---------------- Widget ----------------

struct ReadOnlyTextField : ui::TextField {
	std::string lockedText;

	void setLockedText(const std::string& s) {
		if (lockedText == s)
			return;
		lockedText = s;
		setText(s);
	}

	void step() override {
		if (text != lockedText)
			setText(lockedText);
		ui::TextField::step();
	}

	void onSelectText(const SelectTextEvent& e) override {
		(void) e;
	}
};

struct SampleJockeyWidget : ModuleWidget {
	ReadOnlyTextField* statusField = NULL;

	SampleJockeyWidget(SampleJockey* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/SampleJockey.svg")));

		addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewSilver>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ScrewSilver>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		// 1. Status (tabbable read-only text field)
		statusField = createWidget<ReadOnlyTextField>(Vec(32.f, 8.f));
		statusField->box.size = Vec(box.size.x - 64.f, 22.f);
		statusField->placeholder = "Current Slot";
		if (module)
			statusField->setLockedText(module->getStatusText());
		else
			statusField->setLockedText("Slot 01: No sample loaded | FX1 Off FX2 Off FX3 Off");
		addChild(statusField);

		// 2. Selected-slot selectors (panel band with slot Trigger row)
		// 3. Selected-slot editor
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(722.f, 74.f), module, SampleJockey::SLOT_SELECT_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(782.f, 74.f), module, SampleJockey::SLOT_PITCH_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(842.f, 74.f), module, SampleJockey::SLOT_PLAY_MODE_PARAM));

		// 2. Slots 1-16 complete per column
		for (int s = 0; s < SampleJockey::SLOTS; s++) {
			float x = 40.f + s * 40.f;
			addInput(createInputCentered<PJ301MPort>(Vec(x, 74.f), module, SampleJockey::slotInputId(s, SampleJockey::SLOT_TRIGGER_IN)));
			addInput(createInputCentered<PJ301MPort>(Vec(x, 100.f), module, SampleJockey::slotInputId(s, SampleJockey::SLOT_AUDIO_IN)));
			addInput(createInputCentered<PJ301MPort>(Vec(x, 126.f), module, SampleJockey::slotInputId(s, SampleJockey::SLOT_CV1_IN)));
			addInput(createInputCentered<PJ301MPort>(Vec(x, 152.f), module, SampleJockey::slotInputId(s, SampleJockey::SLOT_CV2_IN)));
			addInput(createInputCentered<PJ301MPort>(Vec(x, 178.f), module, SampleJockey::slotInputId(s, SampleJockey::SLOT_CV3_IN)));
			addInput(createInputCentered<PJ301MPort>(Vec(x, 204.f), module, SampleJockey::slotInputId(s, SampleJockey::SLOT_PITCH_CV_IN)));
			addParam(createParamCentered<RoundBlackKnob>(Vec(x, 230.f), module, SampleJockey::slotParamId(s, SampleJockey::SLOT_LEVEL)));
			addParam(createParamCentered<RoundBlackKnob>(Vec(x, 256.f), module, SampleJockey::slotParamId(s, SampleJockey::SLOT_PAN)));
		}

		for (int p = 0; p < SampleJockey::PROCS; p++) {
			float y = 290.f + p * 38.f;
			addParam(createParamCentered<RoundBlackSnapKnob>(Vec(712.f, y), module, SampleJockey::fxEditorParamId(p, SampleJockey::FX_TYPE)));
			addParam(createParamCentered<RoundBlackKnob>(Vec(764.f, y), module, SampleJockey::fxEditorParamId(p, SampleJockey::FX_MIX)));
			addParam(createParamCentered<RoundBlackKnob>(Vec(816.f, y), module, SampleJockey::fxEditorParamId(p, SampleJockey::FX_EDIT1)));
			addParam(createParamCentered<RoundBlackKnob>(Vec(868.f, y), module, SampleJockey::fxEditorParamId(p, SampleJockey::FX_EDIT2)));
			addParam(createParamCentered<RoundBlackKnob>(Vec(920.f, y), module, SampleJockey::fxEditorParamId(p, SampleJockey::FX_EDIT3)));
		}

		// 4. Group section (tab order: Group A, Group B, Crossfader, CV input/mode/amount, Tempo input/division)
		addParam(createParamCentered<RoundBlackKnob>(Vec(712.f, 404.f), module, SampleJockey::GROUP_A_LEVEL_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(Vec(764.f, 404.f), module, SampleJockey::GROUP_B_LEVEL_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(Vec(816.f, 404.f), module, SampleJockey::GROUP_CROSSFADER_PARAM));
		addInput(createInputCentered<PJ301MPort>(Vec(712.f, 440.f), module, SampleJockey::GROUP_CROSSFADER_CV_INPUT));
		addParam(createParamCentered<CKSSThree>(Vec(764.f, 440.f), module, SampleJockey::GROUP_CROSSFADER_CV_MODE_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(Vec(816.f, 440.f), module, SampleJockey::GROUP_CROSSFADER_CV_AMOUNT_PARAM));
		addInput(createInputCentered<PJ301MPort>(Vec(868.f, 440.f), module, SampleJockey::TEMPO_CLOCK_INPUT));
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(868.f, 404.f), module, SampleJockey::TEMPO_CLOCK_DIVISION_PARAM));

		// 5. Master section
		addParam(createParamCentered<RoundBlackKnob>(Vec(712.f, 478.f), module, SampleJockey::MASTER_LEVEL_PARAM));
		addParam(createParamCentered<CKSS>(Vec(764.f, 478.f), module, SampleJockey::MASTER_MUTE_PARAM));
		addParam(createParamCentered<CKSS>(Vec(816.f, 478.f), module, SampleJockey::MASTER_PROTECTION_PARAM));

		// 6. Outputs (paired tab order)
		addOutput(createOutputCentered<PJ301MPort>(Vec(700.f, 516.f), module, SampleJockey::GROUP_A_LEFT_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(748.f, 516.f), module, SampleJockey::GROUP_A_RIGHT_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(796.f, 516.f), module, SampleJockey::GROUP_B_LEFT_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(844.f, 516.f), module, SampleJockey::GROUP_B_RIGHT_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(892.f, 516.f), module, SampleJockey::MASTER_LEFT_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(940.f, 516.f), module, SampleJockey::MASTER_RIGHT_OUTPUT));
	}

	void step() override {
		ModuleWidget::step();
		if (module) {
			auto* m = dynamic_cast<SampleJockey*>(module);
			if (m) {
				if (statusField)
					statusField->setLockedText(m->getStatusText());
				m->processPortPrepares();
			}
		}
	}

	void withHistory(SampleJockey* m, std::function<void()> fn) {
		json_t* oldJ = m->toJson();
		fn();
		history::ModuleChange* h = new history::ModuleChange;
		h->moduleId = m->id;
		h->oldModuleJ = oldJ;
		h->newModuleJ = m->toJson();
		APP->history->push(h);
	}

	void appendContextMenu(Menu* menu) override {
		SampleJockey* m = dynamic_cast<SampleJockey*>(module);
		if (!m)
			return;

		menu->addChild(new MenuSeparator);

		auto loadGroup = [&](Menu* parent, const char* label, int firstSlot) {
			parent->addChild(createSubmenuItem(label, "", [=](Menu* sub) {
				for (int i = 0; i < 8; i++) {
					int slot = firstSlot + i;
					sub->addChild(createMenuItem(m->loadMenuLabel(slot), "", [=]() {
						osdialog_filters* filters = osdialog_filters_parse("WAV:wav");
						char* pathC = osdialog_file(OSDIALOG_OPEN, NULL, NULL, filters);
						osdialog_filters_free(filters);
						if (!pathC)
							return;
						std::string path = pathC;
						std::free(pathC);
						m->loadSampleFromDialog(slot, path);
					}));
				}
			}));
		};
		menu->addChild(createSubmenuItem("Load Sample", "", [=](Menu* sub) {
			loadGroup(sub, "Group A", 0);
			loadGroup(sub, "Group B", 8);
		}));

		auto clearGroup = [&](Menu* parent, const char* label, int firstSlot) {
			parent->addChild(createSubmenuItem(label, "", [=](Menu* sub) {
				for (int i = 0; i < 8; i++) {
					int slot = firstSlot + i;
					char text[48];
					std::snprintf(text, sizeof(text), "Slot %02d: Clear sample", slot + 1);
					bool disabled = m->slotEmptyForClear(slot);
					sub->addChild(createMenuItem(text, "", [=]() { m->clearSample(slot); }, disabled));
				}
			}));
		};
		menu->addChild(createSubmenuItem("Clear Sample", "", [=](Menu* sub) {
			clearGroup(sub, "Group A", 0);
			clearGroup(sub, "Group B", 8);
		}));

		auto checklist = [&](const char* label, std::function<int()> getter, std::function<void(int)> setter, const std::vector<const char*>& names) {
			menu->addChild(createSubmenuItem(label, "", [=](Menu* sub) {
				for (std::size_t i = 0; i < names.size(); i++) {
					int v = (int) i;
					sub->addChild(createCheckMenuItem(names[i], "", [=]() { return getter() == v; }, [=]() {
						withHistory(m, [=]() { setter(v); });
					}));
				}
			}));
		};
		checklist("Group Crossfader Curve", [=]() { std::lock_guard<std::recursive_mutex> l(m->dataMutex); return m->curve; }, [=](int v) {
			std::lock_guard<std::recursive_mutex> l(m->dataMutex);
			m->curve = v;
		}, {"Linear", "Logarithmic", "Cut"});
		checklist("Pan Law", [=]() { std::lock_guard<std::recursive_mutex> l(m->dataMutex); return m->panLaw; }, [=](int v) {
			std::lock_guard<std::recursive_mutex> l(m->dataMutex);
			m->panLaw = v;
		}, {"Linear", "-3 dB", "-6 dB"});

		menu->addChild(createMenuItem("Reset module to defaults", "", [=]() {
			withHistory(m, [=]() { m->resetAllDefaults(); });
		}));
	}
};

Model* modelSampleJockey = createModel<SampleJockey, SampleJockeyWidget>("SampleJockey");
