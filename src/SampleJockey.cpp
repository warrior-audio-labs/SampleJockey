#include "plugin.hpp"
#include "ClipboardPath.hpp"
#include "SampleDecoder.hpp"
#include "FxRackPort.hpp"
#include <osdialog.h>
#include <patch.hpp>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <mutex>
#include <random>
#include <string>
#include <vector>
#include <fstream>
#include <cstdint>

// Standard module-menu shortcut fallback for keyboard/RackAccess users.
// RackAccess normally handles Command+Enter (Control+Enter on macOS); if its
// key hook is inactive or throws while building a menu, Rack's own key
// dispatch reaches the module widget and opens the same context menu.
static bool warriorIsModuleMenuKey(int key, int mods, int action) {
	if (action != GLFW_PRESS || (key != GLFW_KEY_ENTER && key != GLFW_KEY_KP_ENTER))
		return false;
	int m = mods & RACK_MOD_MASK;
	if (m == RACK_MOD_CTRL)
		return true;
#if defined ARCH_MAC
	if (m == GLFW_MOD_CONTROL)
		return true;
#endif
	return false;
}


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

static std::string sjBasename(const std::string& path) {
	std::size_t slash = path.find_last_of("/\\");
	return (slash == std::string::npos) ? path : path.substr(slash + 1);
}
static std::string sjJoin(const std::string& a, const std::string& b) {
	if (a.empty()) return b;
	if (b.empty()) return a;
	return system::join(a, b);
}
static bool sjFileExists(const std::string& path) {
	if (path.empty()) return false;
	return system::isFile(path);
}
static bool sjSamePath(const std::string& a, const std::string& b) {
	if (a.empty() || b.empty()) return false;
	return a == b;
}
static uint64_t sjFnv1a64(const std::string& s) {
	uint64_t h = 1469598103934665603ULL;
	for (unsigned char c : s) { h ^= (uint64_t)c; h *= 1099511628211ULL; }
	return h;
}
static std::string sjShortHash(const std::string& s) {
	uint64_t h = sjFnv1a64(s);
	char buf[16];
	std::snprintf(buf, sizeof(buf), "%06x", (unsigned) (h & 0xFFFFFFULL));
	return std::string(buf);
}
static bool sjCopyFile(const std::string& src, const std::string& dst) {
	if (src.empty() || dst.empty()) return false;
	if (sjSamePath(src, dst)) return true;
	std::ifstream in(src, std::ios::binary);
	if (!in) return false;
	std::ofstream out(dst, std::ios::binary | std::ios::trunc);
	if (!out) return false;
	char buf[32768];
	while (in) {
		in.read(buf, sizeof(buf));
		std::streamsize n = in.gcount();
		if (n > 0) {
			out.write(buf, n);
			if (!out) return false;
		}
	}
	out.flush();
	return (bool) out;
}
static std::string sjPatchDir() {
	if (!APP || !APP->patch) return std::string();
	std::string patchPath = APP->patch->path;
	if (patchPath.empty()) return std::string();
	return system::getDirectory(patchPath);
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

static bool sjParseFloat(const std::string& s, float* out) {
	const char* c = s.c_str();
	while (*c && !((*c >= '0' && *c <= '9') || *c == '-' || *c == '+')) c++;
	if (!*c) return false;
	char* end = nullptr;
	float v = std::strtof(c, &end);
	if (end == c || !std::isfinite(v)) return false;
	*out = v;
	return true;
}

struct SpeedParamQuantity : ParamQuantity {
	float mult() {
		float f = clampf(sanitizef(getValue()), 0.f, 1.f);
		return 0.25f * std::pow(16.f, f);
	}
	std::string getDisplayValueString() override { return string::f("×%.2f", (double) mult()); }
	float getDisplayValue() override { return mult(); }
	void setDisplayValue(float v) override {
		float m = clampf(sanitizef(v), 0.25f, 4.f);
		setValue(clampf(std::log(m / 0.25f) / std::log(16.f), 0.f, 1.f));
	}
	void setDisplayValueString(std::string s) override {
		float v = 0.f;
		if (sjParseFloat(s, &v)) setDisplayValue(v);
	}
};

struct MultParamQuantity : ParamQuantity {
	std::string getDisplayValueString() override {
		return string::f("×%.2f", (double) clampf(sanitizef(getValue()), 1.f, 5.f));
	}
	void setDisplayValueString(std::string s) override {
		float v = 0.f;
		if (sjParseFloat(s, &v)) setValue(clampf(v, 1.f, 5.f));
	}
};

struct SliceCountQuantity : ParamQuantity {
	std::string getDisplayValueString() override {
		return string::f("%d slices", clampi((int) std::round(sanitizef(getValue())), 2, 64));
	}
	void setDisplayValueString(std::string s) override {
		float v = 0.f;
		if (sjParseFloat(s, &v)) setValue((float) clampi((int) std::round(v), 2, 64));
	}
};

struct PatternLengthQuantity : ParamQuantity {
	std::string getDisplayValueString() override {
		return string::f("%d steps", clampi((int) std::round(sanitizef(getValue())), 1, 64));
	}
	void setDisplayValueString(std::string s) override {
		float v = 0.f;
		if (sjParseFloat(s, &v)) setValue((float) clampi((int) std::round(v), 1, 64));
	}
};

struct StepRepeatQuantity : ParamQuantity {
	std::string getDisplayValueString() override {
		return string::f("%d repeats", clampi((int) std::round(sanitizef(getValue())), 1, 8));
	}
	void setDisplayValueString(std::string s) override {
		float v = 0.f;
		if (sjParseFloat(s, &v)) setValue((float) clampi((int) std::round(v), 1, 8));
	}
};

struct StepSliceQuantity : ParamQuantity {
	std::string getDisplayValueString() override {
		return string::f("Slice %d", clampi((int) std::round(sanitizef(getValue())), 0, 63) + 1);
	}
	void setDisplayValueString(std::string s) override {
		float v = 0.f;
		if (sjParseFloat(s, &v)) setValue((float) clampi((int) std::round(v) - 1, 0, 63));
	}
};

struct StepSelectQuantity : ParamQuantity {
	std::string getDisplayValueString() override {
		int idx = clampi((int) std::round(sanitizef(getValue())), 0, 63);
		return string::f("Bar %d Step %d", idx / 16 + 1, idx % 16 + 1);
	}
	void setDisplayValueString(std::string s) override {
		float v = 0.f;
		if (sjParseFloat(s, &v)) setValue((float) clampi((int) std::round(v) - 1, 0, 63));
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
		SLOT1_BUTTON_PARAM, SLOT2_BUTTON_PARAM, SLOT3_BUTTON_PARAM, SLOT4_BUTTON_PARAM,
		SLOT5_BUTTON_PARAM, SLOT6_BUTTON_PARAM, SLOT7_BUTTON_PARAM, SLOT8_BUTTON_PARAM,
		SLOT9_BUTTON_PARAM, SLOT10_BUTTON_PARAM, SLOT11_BUTTON_PARAM, SLOT12_BUTTON_PARAM,
		SLOT13_BUTTON_PARAM, SLOT14_BUTTON_PARAM, SLOT15_BUTTON_PARAM, SLOT16_BUTTON_PARAM,
		GROUP1_BUTTON_PARAM, GROUP2_BUTTON_PARAM, GROUP3_BUTTON_PARAM, GROUP4_BUTTON_PARAM,
		GROUP5_BUTTON_PARAM, GROUP6_BUTTON_PARAM, GROUP7_BUTTON_PARAM, GROUP8_BUTTON_PARAM,
		// Record/Slicing/Sequencing amendment (appended editor + step + global params).
		SLOT_SPEED_PARAM,
		SLOT_LINK_PARAM,
		SLOT_REVERSE_PARAM,
		SLOT_LOOP_START_PARAM,
		SLOT_LOOP_END_PARAM,
		SLOT_LOOP_XFADE_PARAM,
		SLOT_SLICE_COUNT_PARAM,
		SLOT_SLICE_MODE_PARAM,
		SLOT_RECORD_PARAM,
		SLOT_PATTERN_PARAM,
		SLOT_PATTERN_LENGTH_PARAM,
		STEP_SELECT_PARAM,
		STEP_SLICE_PARAM,
		STEP_PITCH_PARAM,
		STEP_VOLUME_PARAM,
		STEP_REVERSE_PARAM,
		STEP_REPEAT_PARAM,
		STEP_PROBABILITY_PARAM,
		STEP_MUTE_PARAM,
		RECORD_THRESHOLD_PARAM,
		TRANSIENT_THRESHOLD_PARAM,
		OVERDUB_PARAM,
		INPUT_MONITORING_PARAM,
		AUTO_RECORD_PARAM,
		// Loop Tempo Sync amendment (appended 2026-12-15, ids at end only)
		SLOT_LOOP_SYNC_PARAM,
		SLOT_LOOP_LENGTH_PARAM,
		// Beat-Quantize Recording amendment (appended 2026-12-16, ids at end only)
		RECORD_LENGTH_BEATS_PARAM,
		BEAT_QUANTIZE_RECORD_PARAM,
		// Focused selected-slot editor (2026-12-19, ids appended for compatibility)
		SLOT_LEVEL_PARAM,
		SLOT_PAN_PARAM,
		// Global Slot Crossfade pair (post-effects), appended for compatibility
		XF_SLOT_A_PARAM,
		XF_SLOT_B_PARAM,
		XF_POS_PARAM,
		XF_CV_MODE_PARAM,
		XF_CV_AMOUNT_PARAM,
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
		POLY_PITCH_INPUT,
		POLY_GATE_INPUT,
		GROUP1_CV_INPUT, GROUP2_CV_INPUT, GROUP3_CV_INPUT, GROUP4_CV_INPUT,
		GROUP5_CV_INPUT, GROUP6_CV_INPUT, GROUP7_CV_INPUT, GROUP8_CV_INPUT,
		SLOT1_SLICE_CV_INPUT, SLOT2_SLICE_CV_INPUT, SLOT3_SLICE_CV_INPUT, SLOT4_SLICE_CV_INPUT,
		SLOT5_SLICE_CV_INPUT, SLOT6_SLICE_CV_INPUT, SLOT7_SLICE_CV_INPUT, SLOT8_SLICE_CV_INPUT,
		SLOT9_SLICE_CV_INPUT, SLOT10_SLICE_CV_INPUT, SLOT11_SLICE_CV_INPUT, SLOT12_SLICE_CV_INPUT,
		SLOT13_SLICE_CV_INPUT, SLOT14_SLICE_CV_INPUT, SLOT15_SLICE_CV_INPUT, SLOT16_SLICE_CV_INPUT,
		XF_CV_INPUT,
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
	// Focused selected-slot level/pan (2026-12-19). Per-slot values stored here; UI edits selected slot.
	float storedLevelDb[SLOTS] = {};
	float storedPan[SLOTS] = {};

	// Record/Slicing/Sequencing amendment stored state (per slot).
	float storedSpeed[SLOTS];
	bool storedLink[SLOTS] = {};
	bool storedReverse[SLOTS] = {};
	float storedLoopStart[SLOTS] = {};
	float storedLoopEnd[SLOTS];
	float storedLoopXfade[SLOTS] = {};
	int storedSliceCount[SLOTS];
	int storedSliceMode[SLOTS] = {};
	bool storedPatternOn[SLOTS] = {};
	int storedPatternLen[SLOTS];
	bool storedLoopSync[SLOTS] = {};
	int storedLoopSyncSteps[SLOTS]; // index into {1,2,4,8,16,32,64}
	int loopSyncPitchMode = 0; // 0 = Tempo Rate Only (default), 1 = Transpose at Sync (context menu)
	struct PatStep {
		int slice = 0;
		float pitch = 0.f;
		float volume = 1.f;
		bool reverse = false;
		int repeat = 1;
		float probability = 1.f;
		bool mute = false;
	};
	PatStep pattern[SLOTS][64];
	int selectedStep = 0;
	std::vector<double> slicePoints[SLOTS];
	bool sliceDirty[SLOTS] = {};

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
	std::string sampleRelativePaths[SLOTS];

	struct SlotRuntime {
		double position = 0.0;
		bool playing = false;
		bool loopOn = false;
		bool sampleGatePrev = false;
		bool prevGateLevel = false;
		// Polyphony amendment: global allocation state per slot.
		bool polyAssigned = false;
		int polyChannel = -1;
		uint64_t polyStart = 0;
		float polyPitchV = 0.f;
		bool polyEdgeNow = false;
		bool prevPolyGateLevel = false;
		// Buttons/groups/MIDI amendment state.
		bool prevToggleLevel = false;
		bool prevLevelNow = false;
		// Record/Slicing/Sequencing amendment state.
		double curLo = 0.0, curHi = 0.0;
		int curSlice = -1;
		bool curReverse = false;
		bool patActive = false;
		float patVol = 1.f;
		float patPitchAdd = 0.f;
		int patRepeatsLeft = 0;
		int patStep = 0;
		bool patTriggerNow = false;
		int patTrigSlice = -1;
		float patTrigPitch = 0.f;
		float patTrigVol = 1.f;
		bool patTrigRev = false;
		int patTrigRepeat = 1;
		int recState = 0; // 0 idle, 1 armed manual, 2 armed auto, 3 capturing
		// Beat-Quantize Recording amendment state.
		bool quantActive = false;
		long long quantTargetFrames = 0;
		long long quantCaptured = 0;
		int quantLastAbove = -1;
		bool recAutoOrigin = false;
		std::vector<float> recBuf;
		std::vector<float> preBuf;
		int preIdx = 0;
		int preCount = 0;
		int recSilence = 0;
		double recSr = 44100.0;
		dsp::SchmittTrigger trigger;
		// Stops playback. prevGateLevel is intentionally left alone here so
		// load/mode-change stops do not produce a spurious Gate retrigger;
		// resetAll() (patch load / module reset) clears it with the trigger.
		void stop() {
			position = 0.0;
			playing = false;
			loopOn = false;
			sampleGatePrev = false;
			polyAssigned = false;
			polyChannel = -1;
			polyPitchV = 0.f;
			polyEdgeNow = false;
			prevPolyGateLevel = false;
			prevToggleLevel = false;
			prevLevelNow = false;
			curLo = 0.0;
			curHi = 0.0;
			curSlice = -1;
			curReverse = false;
			patActive = false;
			patVol = 1.f;
			patPitchAdd = 0.f;
			patRepeatsLeft = 0;
			patStep = 0;
			patTriggerNow = false;
			recState = 0;
			recAutoOrigin = false;
			recBuf.clear();
			preBuf.clear();
			preIdx = 0;
			preCount = 0;
			recSilence = 0;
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
	float lastLevelDb = std::numeric_limits<float>::quiet_NaN();
	float lastPan = std::numeric_limits<float>::quiet_NaN();
	int lastFxType[PROCS] = {-1, -1, -1};
	float lastFxMix[PROCS] = {-1.f, -1.f, -1.f};
	float lastFxEdit1[PROCS] = {-1.f, -1.f, -1.f};
	float lastFxEdit2[PROCS] = {-1.f, -1.f, -1.f};
	float lastFxEdit3[PROCS] = {-1.f, -1.f, -1.f};
	// Record/Slicing/Sequencing editor trackers.
	float lastSpeed = -1.f;
	int lastLink = -1;
	int lastReverse = -1;
	float lastLoopStart = -1.f;
	float lastLoopEnd = -1.f;
	float lastLoopXfade = -1.f;
	int lastSliceCount = -1;
	int lastSliceMode = -1;
	int lastPatternOn = -1;
	int lastPatternLen = -1;
	int lastLoopSync = -1;
	int lastLoopSyncLen = -1;
	int lastStepSel = -1;
	int lastStepSlice = -1;
	int lastStepPitch = -1;
	float lastStepVol = -1.f;
	int lastStepRev = -1;
	int lastStepRep = -1;
	float lastStepProb = -1.f;
	int lastStepMute = -1;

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

	// Polyphony amendment state: 0 = Distribute (default), 1 = Broadcast.
	int polyRouting = 0;
	uint64_t polyCounter = 0;
	dsp::SchmittTrigger polyGateTrig[16];
	bool polyGateHigh[16] = {};
	bool polyGateEdge[16] = {};

	// Buttons/groups/MIDI amendment state.
	int groupMask[16] = {};      // bit g set = slot belongs to trigger group g+1
	int groupToggleMode = 0;     // 0 = Exclusive (default), 1 = Independent
	dsp::SchmittTrigger groupCvTrig[8];
	bool groupCvHigh[8] = {};
	bool groupCvEdge[8] = {};
	bool prevGroupToggle[8] = {};
	bool groupToggleLevel[8] = {};
	bool groupHighNow[8] = {};
	bool groupEdgeNow[8] = {};
	midi::InputQueue midiInput;
	int midiInChannel = 0; // 0 = Omni, else 1..16
	bool midiNoteHeld[128] = {};
	bool midiSlotEdge[16] = {};
	bool midiGroupEdge[8] = {};
	int slicePtr[16] = {};
	bool prevRecordParam = false;
	int recSlotManual = -1;
	std::mt19937 probRng{99991u};

	std::string transientText;
	bool transientActive = false;
	std::recursive_mutex dataMutex;

	SampleJockey() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);

		for (int s = 0; s < SLOTS; s++) {
			int n = s + 1;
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
		configParam<GainDbParamQuantity>(SLOT_LEVEL_PARAM, -90.f, 90.f, 0.f, "Slot Level");
		configParam<PanParamQuantity>(SLOT_PAN_PARAM, -1.f, 1.f, 0.f, "Slot Pan");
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

		// Global slot crossfade (post-effects pair)
		configParam(XF_SLOT_A_PARAM, 0.f, 16.f, 0.f, "Crossfade Slot A");
		paramQuantities[XF_SLOT_A_PARAM]->snapEnabled = true;
		configParam(XF_SLOT_B_PARAM, 0.f, 16.f, 0.f, "Crossfade Slot B");
		paramQuantities[XF_SLOT_B_PARAM]->snapEnabled = true;
		configParam(XF_POS_PARAM, 0.f, 1.f, 0.5f, "Slot Crossfade Position", "%", 0.f, 100.f);
		configSwitch(XF_CV_MODE_PARAM, 0.f, 2.f, 0.f, "Slot Crossfade CV Mode", {"Off", "Attenuator", "Attenuverter"});
		configParam(XF_CV_AMOUNT_PARAM, 0.f, 1.f, 1.f, "Slot Crossfade CV Amount", "%", 0.f, 100.f);
		configSwitch(TEMPO_CLOCK_DIVISION_PARAM, 0.f, 7.f, 3.f, "Tempo Clock Division", {"Quarter", "8ths", "8th triplet", "16ths", "16th triplet", "32nds", "32nd triplet", "64ths"});
		paramQuantities[TEMPO_CLOCK_DIVISION_PARAM]->snapEnabled = true;
		configParam<GainDbParamQuantity>(MASTER_LEVEL_PARAM, -90.f, 90.f, 0.f, "Master Level");
		configSwitch(MASTER_MUTE_PARAM, 0.f, 1.f, 0.f, "Master Mute", {"Off", "On"});
		configSwitch(MASTER_PROTECTION_PARAM, 0.f, 1.f, 1.f, "Master Output Protection", {"Off", "On"});
		configSwitch(SLOT1_BUTTON_PARAM, 0.f, 1.f, 0.f, "Slot 1 Play Button", {"Off", "On"});
		configSwitch(SLOT2_BUTTON_PARAM, 0.f, 1.f, 0.f, "Slot 2 Play Button", {"Off", "On"});
		configSwitch(SLOT3_BUTTON_PARAM, 0.f, 1.f, 0.f, "Slot 3 Play Button", {"Off", "On"});
		configSwitch(SLOT4_BUTTON_PARAM, 0.f, 1.f, 0.f, "Slot 4 Play Button", {"Off", "On"});
		configSwitch(SLOT5_BUTTON_PARAM, 0.f, 1.f, 0.f, "Slot 5 Play Button", {"Off", "On"});
		configSwitch(SLOT6_BUTTON_PARAM, 0.f, 1.f, 0.f, "Slot 6 Play Button", {"Off", "On"});
		configSwitch(SLOT7_BUTTON_PARAM, 0.f, 1.f, 0.f, "Slot 7 Play Button", {"Off", "On"});
		configSwitch(SLOT8_BUTTON_PARAM, 0.f, 1.f, 0.f, "Slot 8 Play Button", {"Off", "On"});
		configSwitch(SLOT9_BUTTON_PARAM, 0.f, 1.f, 0.f, "Slot 9 Play Button", {"Off", "On"});
		configSwitch(SLOT10_BUTTON_PARAM, 0.f, 1.f, 0.f, "Slot 10 Play Button", {"Off", "On"});
		configSwitch(SLOT11_BUTTON_PARAM, 0.f, 1.f, 0.f, "Slot 11 Play Button", {"Off", "On"});
		configSwitch(SLOT12_BUTTON_PARAM, 0.f, 1.f, 0.f, "Slot 12 Play Button", {"Off", "On"});
		configSwitch(SLOT13_BUTTON_PARAM, 0.f, 1.f, 0.f, "Slot 13 Play Button", {"Off", "On"});
		configSwitch(SLOT14_BUTTON_PARAM, 0.f, 1.f, 0.f, "Slot 14 Play Button", {"Off", "On"});
		configSwitch(SLOT15_BUTTON_PARAM, 0.f, 1.f, 0.f, "Slot 15 Play Button", {"Off", "On"});
		configSwitch(SLOT16_BUTTON_PARAM, 0.f, 1.f, 0.f, "Slot 16 Play Button", {"Off", "On"});
		configSwitch(GROUP1_BUTTON_PARAM, 0.f, 1.f, 0.f, "Trigger Group 1 Button", {"Off", "On"});
		configSwitch(GROUP2_BUTTON_PARAM, 0.f, 1.f, 0.f, "Trigger Group 2 Button", {"Off", "On"});
		configSwitch(GROUP3_BUTTON_PARAM, 0.f, 1.f, 0.f, "Trigger Group 3 Button", {"Off", "On"});
		configSwitch(GROUP4_BUTTON_PARAM, 0.f, 1.f, 0.f, "Trigger Group 4 Button", {"Off", "On"});
		configSwitch(GROUP5_BUTTON_PARAM, 0.f, 1.f, 0.f, "Trigger Group 5 Button", {"Off", "On"});
		configSwitch(GROUP6_BUTTON_PARAM, 0.f, 1.f, 0.f, "Trigger Group 6 Button", {"Off", "On"});
		configSwitch(GROUP7_BUTTON_PARAM, 0.f, 1.f, 0.f, "Trigger Group 7 Button", {"Off", "On"});
		configSwitch(GROUP8_BUTTON_PARAM, 0.f, 1.f, 0.f, "Trigger Group 8 Button", {"Off", "On"});
		configParam<SpeedParamQuantity>(SLOT_SPEED_PARAM, 0.f, 1.f, 0.5f, "Slot Speed");
		configSwitch(SLOT_LINK_PARAM, 0.f, 1.f, 0.f, "Slot Link Speed/Pitch", {"Off", "On"});
		configSwitch(SLOT_REVERSE_PARAM, 0.f, 1.f, 0.f, "Slot Reverse", {"Off", "On"});
		configParam(SLOT_LOOP_START_PARAM, 0.f, 1.f, 0.f, "Slot Loop Start", "%", 0.f, 100.f);
		configParam(SLOT_LOOP_END_PARAM, 0.f, 1.f, 1.f, "Slot Loop End", "%", 0.f, 100.f);
		configParam(SLOT_LOOP_XFADE_PARAM, 0.f, 1.f, 0.f, "Slot Loop Crossfade", "%", 0.f, 100.f);
		configParam<SliceCountQuantity>(SLOT_SLICE_COUNT_PARAM, 2.f, 64.f, 16.f, "Slot Slice Count");
		paramQuantities[SLOT_SLICE_COUNT_PARAM]->snapEnabled = true;
		configSwitch(SLOT_SLICE_MODE_PARAM, 0.f, 3.f, 0.f, "Slot Slice Mode", {"Off", "Equal", "Transient", "Manual"});
		paramQuantities[SLOT_SLICE_MODE_PARAM]->snapEnabled = true;
		configSwitch(SLOT_RECORD_PARAM, 0.f, 1.f, 0.f, "Slot Record", {"Off", "On"});
		configSwitch(SLOT_PATTERN_PARAM, 0.f, 1.f, 0.f, "Slot Pattern", {"Off", "On"});
		configParam<PatternLengthQuantity>(SLOT_PATTERN_LENGTH_PARAM, 1.f, 64.f, 16.f, "Slot Pattern Length");
		paramQuantities[SLOT_PATTERN_LENGTH_PARAM]->snapEnabled = true;
		configParam<StepSelectQuantity>(STEP_SELECT_PARAM, 0.f, 63.f, 0.f, "Step");
		paramQuantities[STEP_SELECT_PARAM]->snapEnabled = true;
		configParam<StepSliceQuantity>(STEP_SLICE_PARAM, 0.f, 63.f, 0.f, "Step Slice");
		paramQuantities[STEP_SLICE_PARAM]->snapEnabled = true;
		configParam<SemitonesQuantity>(STEP_PITCH_PARAM, -24.f, 24.f, 0.f, "Step Pitch");
		paramQuantities[STEP_PITCH_PARAM]->snapEnabled = true;
		configParam(STEP_VOLUME_PARAM, 0.f, 1.f, 1.f, "Step Volume", "%", 0.f, 100.f);
		configSwitch(STEP_REVERSE_PARAM, 0.f, 1.f, 0.f, "Step Reverse", {"Off", "On"});
		configParam<StepRepeatQuantity>(STEP_REPEAT_PARAM, 1.f, 8.f, 1.f, "Step Repeat");
		paramQuantities[STEP_REPEAT_PARAM]->snapEnabled = true;
		configParam(STEP_PROBABILITY_PARAM, 0.f, 1.f, 1.f, "Step Probability", "%", 0.f, 100.f);
		configSwitch(STEP_MUTE_PARAM, 0.f, 1.f, 0.f, "Step Mute", {"Off", "On"});
		configParam<GainDbParamQuantity>(RECORD_THRESHOLD_PARAM, -60.f, 0.f, -40.f, "Record Threshold");
		configParam<MultParamQuantity>(TRANSIENT_THRESHOLD_PARAM, 1.f, 5.f, 1.5f, "Transient Threshold");
		configSwitch(OVERDUB_PARAM, 0.f, 1.f, 0.f, "Overdub", {"Off", "On"});
		configSwitch(INPUT_MONITORING_PARAM, 0.f, 1.f, 0.f, "Input Monitoring", {"Off", "On"});
		configSwitch(AUTO_RECORD_PARAM, 0.f, 1.f, 0.f, "Auto Record", {"Off", "On"});
	configSwitch(SLOT_LOOP_SYNC_PARAM, 0.f, 1.f, 1.f, "Slot Loop Sync", {"Off", "On"});
	configSwitch(SLOT_LOOP_LENGTH_PARAM, 0.f, 6.f, 2.f, "Slot Loop Sync Length", {"1 step", "2 steps", "4 steps", "8 steps", "16 steps (1 bar at 16ths)", "32 steps", "64 steps"});
	paramQuantities[SLOT_LOOP_LENGTH_PARAM]->snapEnabled = true;
		configParam(RECORD_LENGTH_BEATS_PARAM, 1.f, 32.f, 4.f, "Record Length Beats", " beats");
		paramQuantities[RECORD_LENGTH_BEATS_PARAM]->snapEnabled = true;
		configSwitch(BEAT_QUANTIZE_RECORD_PARAM, 0.f, 1.f, 0.f, "Beat Quantize Record", {"Off", "On"});

		configInput(GROUP_CROSSFADER_CV_INPUT, "Group Crossfader CV Input");
		configInput(XF_CV_INPUT, "Slot Crossfade CV Input");
		configInput(TEMPO_CLOCK_INPUT, "Tempo Clock Input");
		configInput(POLY_PITCH_INPUT, "Poly Pitch Input");
		configInput(POLY_GATE_INPUT, "Poly Gate Input");
		configInput(GROUP1_CV_INPUT, "Trigger Group 1 CV Input");
		configInput(GROUP2_CV_INPUT, "Trigger Group 2 CV Input");
		configInput(GROUP3_CV_INPUT, "Trigger Group 3 CV Input");
		configInput(GROUP4_CV_INPUT, "Trigger Group 4 CV Input");
		configInput(GROUP5_CV_INPUT, "Trigger Group 5 CV Input");
		configInput(GROUP6_CV_INPUT, "Trigger Group 6 CV Input");
		configInput(GROUP7_CV_INPUT, "Trigger Group 7 CV Input");
		configInput(GROUP8_CV_INPUT, "Trigger Group 8 CV Input");
		configInput(SLOT1_SLICE_CV_INPUT, "Slot 1 Slice CV Input");
		configInput(SLOT2_SLICE_CV_INPUT, "Slot 2 Slice CV Input");
		configInput(SLOT3_SLICE_CV_INPUT, "Slot 3 Slice CV Input");
		configInput(SLOT4_SLICE_CV_INPUT, "Slot 4 Slice CV Input");
		configInput(SLOT5_SLICE_CV_INPUT, "Slot 5 Slice CV Input");
		configInput(SLOT6_SLICE_CV_INPUT, "Slot 6 Slice CV Input");
		configInput(SLOT7_SLICE_CV_INPUT, "Slot 7 Slice CV Input");
		configInput(SLOT8_SLICE_CV_INPUT, "Slot 8 Slice CV Input");
		configInput(SLOT9_SLICE_CV_INPUT, "Slot 9 Slice CV Input");
		configInput(SLOT10_SLICE_CV_INPUT, "Slot 10 Slice CV Input");
		configInput(SLOT11_SLICE_CV_INPUT, "Slot 11 Slice CV Input");
		configInput(SLOT12_SLICE_CV_INPUT, "Slot 12 Slice CV Input");
		configInput(SLOT13_SLICE_CV_INPUT, "Slot 13 Slice CV Input");
		configInput(SLOT14_SLICE_CV_INPUT, "Slot 14 Slice CV Input");
		configInput(SLOT15_SLICE_CV_INPUT, "Slot 15 Slice CV Input");
		configInput(SLOT16_SLICE_CV_INPUT, "Slot 16 Slice CV Input");

		configOutput(GROUP_A_LEFT_OUTPUT, "Group A Left Output");
		configOutput(GROUP_B_LEFT_OUTPUT, "Group B Left Output");
		configOutput(GROUP_A_RIGHT_OUTPUT, "Group A Right Output");
		configOutput(GROUP_B_RIGHT_OUTPUT, "Group B Right Output");
		configOutput(MASTER_LEFT_OUTPUT, "Master Left Output");
		configOutput(MASTER_RIGHT_OUTPUT, "Master Right Output");

		for (int s = 0; s < SLOTS; s++) {
			storedPitch[s] = 0;
			storedPlayMode[s] = 0;
			storedLevelDb[s] = 0.f;
			storedPan[s] = 0.f;
			storedSpeed[s] = 0.5f;
			storedLink[s] = false;
			storedReverse[s] = false;
			storedLoopStart[s] = 0.f;
			storedLoopEnd[s] = 1.f;
			storedLoopXfade[s] = 0.f;
			storedSliceCount[s] = 16;
			storedSliceMode[s] = 0;
			storedPatternOn[s] = false;
			storedPatternLen[s] = 16;
			storedLoopSync[s] = true;
			storedLoopSyncSteps[s] = 2;
			sliceDirty[s] = true;
			for (int st = 0; st < 64; st++) {
				PatStep d;
				d.slice = st % 16;
				pattern[s][st] = d;
			}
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

	void loadStepFields(int sel, int step) {
		const PatStep& st = pattern[sel][step];
		params[STEP_SLICE_PARAM].setValue((float) st.slice);
		params[STEP_PITCH_PARAM].setValue(st.pitch);
		params[STEP_VOLUME_PARAM].setValue(st.volume);
		params[STEP_REVERSE_PARAM].setValue(st.reverse ? 1.f : 0.f);
		params[STEP_REPEAT_PARAM].setValue((float) st.repeat);
		params[STEP_PROBABILITY_PARAM].setValue(st.probability);
		params[STEP_MUTE_PARAM].setValue(st.mute ? 1.f : 0.f);
		lastStepSel = step;
		lastStepSlice = st.slice;
		lastStepPitch = (int) std::round(st.pitch);
		lastStepVol = st.volume;
		lastStepRev = st.reverse ? 1 : 0;
		lastStepRep = st.repeat;
		lastStepProb = st.probability;
		lastStepMute = st.mute ? 1 : 0;
	}

	void syncEditorParams() {
		float selRaw = rawParam(SLOT_SELECT_PARAM);
		int sel = std::isfinite(selRaw) ? clampi((int) std::round(selRaw), 0, SLOTS - 1) : clampi(selectedSlot, 0, SLOTS - 1);
		if (sel != lastSelectedSlot) {
			selectedSlot = sel;
			params[SLOT_PITCH_PARAM].setValue((float) storedPitch[sel]);
			params[SLOT_PLAY_MODE_PARAM].setValue((float) storedPlayMode[sel]);
			params[SLOT_LEVEL_PARAM].setValue(storedLevelDb[sel]);
			params[SLOT_PAN_PARAM].setValue(storedPan[sel]);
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
			lastLevelDb = storedLevelDb[sel];
			lastPan = storedPan[sel];
			params[SLOT_SPEED_PARAM].setValue(storedSpeed[sel]);
			params[SLOT_LINK_PARAM].setValue(storedLink[sel] ? 1.f : 0.f);
			params[SLOT_REVERSE_PARAM].setValue(storedReverse[sel] ? 1.f : 0.f);
			params[SLOT_LOOP_START_PARAM].setValue(storedLoopStart[sel]);
			params[SLOT_LOOP_END_PARAM].setValue(storedLoopEnd[sel]);
			params[SLOT_LOOP_XFADE_PARAM].setValue(storedLoopXfade[sel]);
			params[SLOT_SLICE_COUNT_PARAM].setValue((float) storedSliceCount[sel]);
			params[SLOT_SLICE_MODE_PARAM].setValue((float) storedSliceMode[sel]);
			params[SLOT_PATTERN_PARAM].setValue(storedPatternOn[sel] ? 1.f : 0.f);
			params[SLOT_PATTERN_LENGTH_PARAM].setValue((float) storedPatternLen[sel]);
			params[SLOT_LOOP_SYNC_PARAM].setValue(storedLoopSync[sel] ? 1.f : 0.f);
			params[SLOT_LOOP_LENGTH_PARAM].setValue((float) storedLoopSyncSteps[sel]);
			lastSpeed = storedSpeed[sel];
			lastLink = storedLink[sel] ? 1 : 0;
			lastReverse = storedReverse[sel] ? 1 : 0;
			lastLoopStart = storedLoopStart[sel];
			lastLoopEnd = storedLoopEnd[sel];
			lastLoopXfade = storedLoopXfade[sel];
			lastSliceCount = storedSliceCount[sel];
			lastSliceMode = storedSliceMode[sel];
			lastPatternOn = storedPatternOn[sel] ? 1 : 0;
			lastPatternLen = storedPatternLen[sel];
			lastLoopSync = storedLoopSync[sel] ? 1 : 0;
			lastLoopSyncLen = storedLoopSyncSteps[sel];
			int stepNow = clampi((int) std::round(sanitizef(rawParam(STEP_SELECT_PARAM))), 0, 63);
			loadStepFields(sel, stepNow);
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
		float lvl = syncFloatParam(SLOT_LEVEL_PARAM, std::isfinite(lastLevelDb) ? lastLevelDb : storedLevelDb[sel], -90.f, 90.f);
		if (lvl != lastLevelDb) { storedLevelDb[sel] = lvl; lastLevelDb = lvl; }
		float pan = syncFloatParam(SLOT_PAN_PARAM, std::isfinite(lastPan) ? lastPan : storedPan[sel], -1.f, 1.f);
		if (pan != lastPan) { storedPan[sel] = pan; lastPan = pan; }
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
		// Record/Slicing/Sequencing editor fields.
		float spd = syncFloatParam(SLOT_SPEED_PARAM, lastSpeed < 0.f ? storedSpeed[sel] : lastSpeed, 0.f, 1.f);
		if (spd != lastSpeed) { storedSpeed[sel] = spd; lastSpeed = spd; }
		int lnk = syncIntParam(SLOT_LINK_PARAM, lastLink < 0 ? (storedLink[sel] ? 1 : 0) : lastLink, 0, 1);
		if (lnk != lastLink) { storedLink[sel] = lnk > 0; lastLink = lnk; }
		int rev = syncIntParam(SLOT_REVERSE_PARAM, lastReverse < 0 ? (storedReverse[sel] ? 1 : 0) : lastReverse, 0, 1);
		if (rev != lastReverse) { storedReverse[sel] = rev > 0; lastReverse = rev; }
		float ls = syncFloatParam(SLOT_LOOP_START_PARAM, lastLoopStart < 0.f ? storedLoopStart[sel] : lastLoopStart, 0.f, 1.f);
		if (ls != lastLoopStart) { storedLoopStart[sel] = ls; lastLoopStart = ls; }
		float le = syncFloatParam(SLOT_LOOP_END_PARAM, lastLoopEnd < 0.f ? storedLoopEnd[sel] : lastLoopEnd, 0.f, 1.f);
		if (le != lastLoopEnd) { storedLoopEnd[sel] = le; lastLoopEnd = le; }
		float lx = syncFloatParam(SLOT_LOOP_XFADE_PARAM, lastLoopXfade < 0.f ? storedLoopXfade[sel] : lastLoopXfade, 0.f, 1.f);
		if (lx != lastLoopXfade) { storedLoopXfade[sel] = lx; lastLoopXfade = lx; }
		int sc = syncIntParam(SLOT_SLICE_COUNT_PARAM, lastSliceCount < 0 ? storedSliceCount[sel] : lastSliceCount, 2, 64);
		if (sc != lastSliceCount) { storedSliceCount[sel] = sc; lastSliceCount = sc; sliceDirty[sel] = true; }
		int sm = syncIntParam(SLOT_SLICE_MODE_PARAM, lastSliceMode < 0 ? storedSliceMode[sel] : lastSliceMode, 0, 3);
		if (sm != lastSliceMode) { storedSliceMode[sel] = sm; lastSliceMode = sm; sliceDirty[sel] = true; }
		int pon = syncIntParam(SLOT_PATTERN_PARAM, lastPatternOn < 0 ? (storedPatternOn[sel] ? 1 : 0) : lastPatternOn, 0, 1);
		if (pon != lastPatternOn) { storedPatternOn[sel] = pon > 0; lastPatternOn = pon; }
		int plen = syncIntParam(SLOT_PATTERN_LENGTH_PARAM, lastPatternLen < 0 ? storedPatternLen[sel] : lastPatternLen, 1, 64);
		if (plen != lastPatternLen) { storedPatternLen[sel] = plen; lastPatternLen = plen; }
		int lsync = syncIntParam(SLOT_LOOP_SYNC_PARAM, lastLoopSync < 0 ? (storedLoopSync[sel] ? 1 : 0) : lastLoopSync, 0, 1);
		if (lsync != lastLoopSync) { storedLoopSync[sel] = lsync > 0; lastLoopSync = lsync; }
		int llen = syncIntParam(SLOT_LOOP_LENGTH_PARAM, lastLoopSyncLen < 0 ? storedLoopSyncSteps[sel] : lastLoopSyncLen, 0, 6);
		if (llen != lastLoopSyncLen) { storedLoopSyncSteps[sel] = llen; lastLoopSyncLen = llen; }
		// Step editor: select change reloads (no writeback that call), else direct writeback.
		int stepNow = clampi((int) std::round(sanitizef(rawParam(STEP_SELECT_PARAM))), 0, 63);
		if (stepNow != lastStepSel) {
			loadStepFields(sel, stepNow);
		} else {
			PatStep& st = pattern[sel][stepNow];
			int ssl = syncIntParam(STEP_SLICE_PARAM, lastStepSel < 0 ? st.slice : lastStepSlice, 0, 63);
			if (ssl != lastStepSlice) { st.slice = ssl; lastStepSlice = ssl; }
			int spt = syncIntParam(STEP_PITCH_PARAM, lastStepSel < 0 ? (int) std::round(st.pitch) : lastStepPitch, -24, 24);
			if (spt != lastStepPitch) { st.pitch = (float) spt; lastStepPitch = spt; }
			float svol = syncFloatParam(STEP_VOLUME_PARAM, lastStepSel < 0 ? st.volume : lastStepVol, 0.f, 1.f);
			if (svol != lastStepVol) { st.volume = svol; lastStepVol = svol; }
			int srev = syncIntParam(STEP_REVERSE_PARAM, lastStepSel < 0 ? (st.reverse ? 1 : 0) : lastStepRev, 0, 1);
			if (srev != lastStepRev) { st.reverse = srev > 0; lastStepRev = srev; }
			int srep = syncIntParam(STEP_REPEAT_PARAM, lastStepSel < 0 ? st.repeat : lastStepRep, 1, 8);
			if (srep != lastStepRep) { st.repeat = srep; lastStepRep = srep; }
			float sprob = syncFloatParam(STEP_PROBABILITY_PARAM, lastStepSel < 0 ? st.probability : lastStepProb, 0.f, 1.f);
			if (sprob != lastStepProb) { st.probability = sprob; lastStepProb = sprob; }
			int smute = syncIntParam(STEP_MUTE_PARAM, lastStepSel < 0 ? (st.mute ? 1 : 0) : lastStepMute, 0, 1);
			if (smute != lastStepMute) { st.mute = smute > 0; lastStepMute = smute; }
		}
	}

	void resetSyncTrackers() {
		lastSelectedSlot = -1;
		lastPitch = std::numeric_limits<int>::min();
		lastPlayMode = -1;
		lastLevelDb = std::numeric_limits<float>::quiet_NaN();
		lastPan = std::numeric_limits<float>::quiet_NaN();
		lastSpeed = -1.f;
		lastLink = -1;
		lastReverse = -1;
		lastLoopStart = -1.f;
		lastLoopEnd = -1.f;
		lastLoopXfade = -1.f;
		lastSliceCount = -1;
		lastSliceMode = -1;
		lastPatternOn = -1;
		lastPatternLen = -1;
		lastStepSel = -1;
		lastStepSlice = -1;
		lastStepPitch = -1;
		lastStepVol = -1.f;
		lastStepRev = -1;
		lastStepRep = -1;
		lastStepProb = -1.f;
		lastStepMute = -1;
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

	int xfSlotA() { return clampi((int) std::round(paramVal(XF_SLOT_A_PARAM)), 0, SLOTS); }
	int xfSlotB() { return clampi((int) std::round(paramVal(XF_SLOT_B_PARAM)), 0, SLOTS); }
	bool xfActive() {
		int a = xfSlotA();
		int b = xfSlotB();
		return a > 0 && b > 0 && a != b;
	}

	float xfCvContribution() {
		if (!inputs[XF_CV_INPUT].isConnected())
			return 0.f;
		int mode = clampi((int) std::round(paramVal(XF_CV_MODE_PARAM)), 0, 2);
		if (mode == 0)
			return 0.f;
		float raw = clampf(sanitizef(inputs[XF_CV_INPUT].getVoltage(0)) / 10.f, -1.f, 1.f);
		float scaled = raw * clampf(paramVal(XF_CV_AMOUNT_PARAM), 0.f, 1.f);
		return mode == 1 ? std::max(scaled, 0.f) : scaled;
	}

	float xfPosTarget() {
		return clampf(paramVal(XF_POS_PARAM) + xfCvContribution(), 0.f, 1.f);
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

	// ---- Polyphony amendment: global allocation across mono slots ----
	bool slotEligible(int s) {
		auto buf = sampleBuffers[s];
		if (!buf || !buf->loaded())
			return false;
		if (inputs[slotInputId(s, SLOT_AUDIO_IN)].isConnected())
			return false;
		if (inputs[slotInputId(s, SLOT_TRIGGER_IN)].isConnected())
			return false;
		if (inputs[slotInputId(s, SLOT_PITCH_CV_IN)].isConnected())
			return false;
		return true;
	}
	bool slotBusy(int s) {
		return runtime[s].playing || runtime[s].loopOn;
	}
	void unassignPoly(int s) {
		runtime[s].polyAssigned = false;
		runtime[s].polyChannel = -1;
		runtime[s].polyPitchV = 0.f;
	}
	void assignPoly(int s, int ch) {
		runtime[s].polyAssigned = true;
		runtime[s].polyChannel = ch;
		runtime[s].polyStart = ++polyCounter;
		runtime[s].polyEdgeNow = true;
	}
	void processPoly() {
		bool gateConn = inputs[POLY_GATE_INPUT].isConnected();
		int gateCh = gateConn ? clampi(inputs[POLY_GATE_INPUT].getChannels(), 0, 16) : 0;
		int pitchCh = inputs[POLY_PITCH_INPUT].isConnected() ? clampi(inputs[POLY_PITCH_INPUT].getChannels(), 0, 16) : 0;
		for (int ch = 0; ch < 16; ch++) {
			float v = (gateConn && ch < gateCh) ? sanitizef(inputs[POLY_GATE_INPUT].getVoltage(ch)) : 0.f;
			polyGateEdge[ch] = polyGateTrig[ch].process(v);
			polyGateHigh[ch] = polyGateTrig[ch].isHigh();
		}
		// Free finished assignments before allocating new notes.
		for (int s = 0; s < SLOTS; s++) {
			SlotRuntime& rt = runtime[s];
			if (!rt.polyAssigned)
				continue;
			int mode = clampi(storedPlayMode[s], 0, 2);
			bool keep = true;
			if (mode == 0 && !rt.playing)
				keep = false;
			if (mode == 1 && !rt.loopOn)
				keep = false;
			if (mode == 2 && (rt.polyChannel < 0 || rt.polyChannel >= 16 || !polyGateHigh[rt.polyChannel]))
				keep = false;
			if (!keep)
				unassignPoly(s);
		}
		// Allocate rising gate channels in channel order.
		for (int ch = 0; ch < 16; ch++) {
			if (!polyGateEdge[ch])
				continue;
			if (polyRouting == 1) { // Broadcast
				for (int s = 0; s < SLOTS; s++) {
					if (slotEligible(s))
						assignPoly(s, ch);
				}
			} else { // Distribute: lowest free eligible slot, else steal earliest poly-assigned.
				int chosen = -1;
				for (int s = 0; s < SLOTS; s++) {
					if (slotEligible(s) && !runtime[s].polyAssigned && !slotBusy(s)) {
						chosen = s;
						break;
					}
				}
				if (chosen < 0) {
					uint64_t best = UINT64_MAX;
					for (int s = 0; s < SLOTS; s++) {
						if (runtime[s].polyAssigned && slotEligible(s) && runtime[s].polyStart < best) {
							best = runtime[s].polyStart;
							chosen = s;
						}
					}
					if (chosen >= 0) {
						runtime[chosen].stop();
						unassignPoly(chosen);
					}
				}
				if (chosen >= 0)
					assignPoly(chosen, ch);
			}
		}
		for (int s = 0; s < SLOTS; s++) {
			if (!runtime[s].polyAssigned)
				continue;
			int ch = runtime[s].polyChannel;
			runtime[s].polyPitchV = (ch >= 0 && ch < pitchCh) ? sanitizef(inputs[POLY_PITCH_INPUT].getVoltage(ch)) : 0.f;
		}
	}

	// ---- Buttons/groups/MIDI amendment ----
	void processMidi(int64_t frame) {
		midi::Message msg;
		while (midiInput.tryPop(&msg, frame)) {
			int ch = (int) msg.getChannel() + 1;
			if (midiInChannel != 0 && ch != midiInChannel)
				continue;
			uint8_t st = msg.getStatus();
			int note = (int) msg.getNote();
			if (note < 0 || note > 127)
				continue;
			if (st == 0x9 && msg.getValue() > 0) {
				if (!midiNoteHeld[note]) {
					midiNoteHeld[note] = true;
					if (note >= 36 && note <= 43)
						midiGroupEdge[note - 36] = true;
					else if (note >= 44 && note <= 59)
						midiSlotEdge[note - 44] = true;
				}
			} else if (st == 0x8 || (st == 0x9 && msg.getValue() == 0)) {
				midiNoteHeld[note] = false;
			}
		}
	}

	void processGroups() {
		for (int g = 0; g < 8; g++) {
			int cvId = GROUP1_CV_INPUT + g;
			float cvV = inputs[cvId].isConnected() ? sanitizef(inputs[cvId].getVoltage(0)) : 0.f;
			groupCvEdge[g] = groupCvTrig[g].process(cvV);
			groupCvHigh[g] = groupCvTrig[g].isHigh();
			groupToggleLevel[g] = params[GROUP1_BUTTON_PARAM + g].getValue() > 0.5f;
		}
		for (int g = 0; g < 8; g++) {
			bool toggleRise = groupToggleLevel[g] && !prevGroupToggle[g];
			groupEdgeNow[g] = toggleRise || groupCvEdge[g] || midiGroupEdge[g];
		}
		if (groupToggleMode == 0) { // Exclusive: a rising group forces other toggles off.
			for (int g = 0; g < 8; g++) {
				if (!groupEdgeNow[g])
					continue;
				for (int og = 0; og < 8; og++) {
					if (og == g)
						continue;
					if (params[GROUP1_BUTTON_PARAM + og].getValue() > 0.5f)
						params[GROUP1_BUTTON_PARAM + og].setValue(0.f);
					groupToggleLevel[og] = false;
				}
			}
		}
		for (int g = 0; g < 8; g++) {
			groupHighNow[g] = groupToggleLevel[g] || groupCvHigh[g] || midiNoteHeld[36 + g];
			prevGroupToggle[g] = groupToggleLevel[g];
		}
	}

	// ---- Record/Slicing/Sequencing amendment helpers ----
	void recomputeSlices(int s) {
		auto buf = sampleBuffers[s];
		int count = clampi(storedSliceCount[s], 2, 64);
		slicePoints[s].clear();
		if (!buf || !buf->loaded()) {
			for (int i = 0; i <= count; i++)
				slicePoints[s].push_back((double) i / (double) count);
			sliceDirty[s] = false;
			return;
		}
		double frames = (double) buf->frames();
		if (storedSliceMode[s] == 2 && frames > 0.0) { // Transient
			float thr = clampf(paramVal(TRANSIENT_THRESHOLD_PARAM), 1.f, 5.f);
			std::vector<double> pts;
			pts.push_back(0.0);
			double minGap = frames / (double) std::max(1, count);
			double lastPos = -1e18;
			double avg = 0.0;
			bool haveAvg = false;
			const size_t BLOCK = 256;
			for (size_t i0 = 0; i0 < buf->left.size() && (int) pts.size() < count; i0 += BLOCK) {
				size_t n = std::min(BLOCK, buf->left.size() - i0);
				double sum = 0.0;
				for (size_t k = 0; k < n; k++) {
					double v = sanitizef(buf->left[i0 + k]);
					sum += v * v;
				}
				double rms = std::sqrt(sum / (double) std::max<size_t>(n, 1));
				if (!haveAvg) {
					avg = rms;
					haveAvg = true;
					continue;
				}
				double pos = (double) i0;
				if (rms > avg * (double) thr && pos - lastPos >= minGap) {
					pts.push_back(pos / frames);
					lastPos = pos;
				}
				avg = 0.9 * avg + 0.1 * rms;
			}
			if (pts.size() >= 2) {
				pts.push_back(1.0);
				slicePoints[s] = pts;
				sliceDirty[s] = false;
				return;
			}
		}
		for (int i = 0; i <= count; i++)
			slicePoints[s].push_back((double) i / (double) count);
		sliceDirty[s] = false;
	}

	int selectLiveSlice(int s, bool pitchPresent, float pitchVolts) {
		int count = slicePoints[s].size() >= 2 ? (int) slicePoints[s].size() - 1 : 0;
		if (count < 1)
			return -1;
		int sliceCvId = SLOT1_SLICE_CV_INPUT + s;
		if (inputs[sliceCvId].isConnected()) {
			float v = clampf(sanitizef(inputs[sliceCvId].getVoltage(0)), 0.f, 10.f);
			return clampi((int) std::floor(v / 10.f * (float) count), 0, count - 1);
		}
		if (pitchPresent)
			return clampi((int) std::floor((pitchVolts + 2.f) / 4.f * (float) count), 0, count - 1);
		int idx = clampi(slicePtr[s], 0, count - 1);
		slicePtr[s] = (idx + 1) % count;
		return idx;
	}

	void startRegion(int s, bool reverseEff, int sliceIdx, double frames) {
		SlotRuntime& rt = runtime[s];
		double lo = 0.0, hi = frames;
		rt.curSlice = sliceIdx;
		rt.curReverse = reverseEff;
		if (sliceIdx >= 0 && slicePoints[s].size() >= 2 && frames > 0.0) {
			int ci = clampi(sliceIdx, 0, (int) slicePoints[s].size() - 2);
			lo = slicePoints[s][ci] * frames;
			hi = slicePoints[s][ci + 1] * frames;
		} else if (storedPlayMode[s] != 0 && frames > 0.0) {
			lo = clampf(storedLoopStart[s], 0.f, 1.f) * frames;
			hi = clampf(storedLoopEnd[s], 0.f, 1.f) * frames;
		}
		if (hi <= lo) {
			lo = 0.0;
			hi = frames;
		}
		rt.curLo = lo;
		rt.curHi = hi;
		rt.position = reverseEff ? hi - 1e-6 : lo;
		rt.playing = true;
	}

	void processPatterns(bool tempoEdge) {
		if (!tempoEdge)
			return;
		for (int s = 0; s < SLOTS; s++) {
			if (!storedPatternOn[s])
				continue;
			SlotRuntime& rt = runtime[s];
			int len = clampi(storedPatternLen[s], 1, 64);
			int step = clampi(rt.patStep, 0, len - 1);
			const PatStep& st = pattern[s][step];
			rt.patStep = (step + 1) % len;
			auto silentStep = [&]() {
				if (rt.patActive) {
					rt.playing = false;
					rt.patActive = false;
					rt.patRepeatsLeft = 0;
				}
			};
			if (st.mute) {
				silentStep();
				continue;
			}
			float roll = std::uniform_real_distribution<float>(0.f, 1.f)(probRng);
			if (roll >= st.probability) {
				silentStep();
				continue;
			}
			rt.patTriggerNow = true;
			rt.patTrigSlice = st.slice;
			rt.patTrigPitch = st.pitch;
			rt.patTrigVol = st.volume;
			rt.patTrigRev = st.reverse;
			rt.patTrigRepeat = st.repeat;
		}
	}

	// ---- Recording amendment helpers ----
	void seedOverdub(int s, double sr) {
		if (!(paramVal(OVERDUB_PARAM) > 0.5f))
			return;
		auto buf = sampleBuffers[s];
		if (!buf || !buf->loaded() || sr <= 0.0 || buf->sampleRate <= 0)
			return;
		double step = (double) buf->sampleRate / sr;
		size_t outN = (size_t) std::floor((double) buf->frames() / step);
		runtime[s].recBuf.clear();
		runtime[s].recBuf.reserve(outN);
		for (size_t i = 0; i < outN; i++)
			runtime[s].recBuf.push_back(cubicInterp(buf->left, (double) i * step));
	}

	void commitRecording(int s, bool quantizeCommit = false) {
		SlotRuntime& rt = runtime[s];
		if (!rt.recBuf.empty()) {
			auto nd = std::make_shared<DecodedSample>();
			nd->left = std::move(rt.recBuf);
			nd->right = nd->left;
			nd->sampleRate = (std::int64_t) std::round(rt.recSr);
			nd->channels = 1;
			nd->path = "";
			nd->name = "Live recording";
			sampleBuffers[s] = nd;
			samplePaths[s].clear();
			sampleRelativePaths[s].clear();
			sliceDirty[s] = true;
			if (quantizeCommit) {
				storedLoopStart[s] = 0.f;
				storedLoopEnd[s] = 1.f;
				if (s == selectedSlot) {
					params[SLOT_LOOP_START_PARAM].setValue(0.f);
					params[SLOT_LOOP_END_PARAM].setValue(1.f);
				}
			}
			rt.stop();
		}
		rt.recBuf.clear();
		rt.recState = 0;
		rt.recAutoOrigin = false;
		rt.recSilence = 0;
		rt.quantActive = false;
		rt.quantTargetFrames = 0;
		rt.quantCaptured = 0;
		rt.quantLastAbove = -1;
		if (recSlotManual == s)
			recSlotManual = -1;
	}

	void processSlot(int s, const ProcessArgs& args, float& groupL, float& groupR) {
		SlotRuntime& rt = runtime[s];
		auto buf = sampleBuffers[s];

		// Recording amendment: pre-roll + threshold capture (pre-FX dry input).
		{
			bool recConn = inputs[slotInputId(s, SLOT_AUDIO_IN)].isConnected();
			float recIn = recConn ? sanitizef(inputs[slotInputId(s, SLOT_AUDIO_IN)].getVoltage(0)) : 0.f;
			if (recConn) {
				int preN = std::max(1, (int) std::round(args.sampleRate * 0.1));
				if ((int) rt.preBuf.size() != preN) {
					rt.preBuf.assign(preN, 0.f);
					rt.preIdx = 0;
					rt.preCount = 0;
				}
				rt.preBuf[rt.preIdx % preN] = recIn;
				rt.preIdx++;
				rt.preCount = std::min(rt.preCount + 1, preN);
			}
			bool autoRec = paramVal(AUTO_RECORD_PARAM) > 0.5f;
			if (autoRec && recConn && rt.recState == 0) {
				rt.recState = 2;
				rt.recAutoOrigin = true;
				rt.recSilence = 0;
				rt.recBuf.clear();
				seedOverdub(s, args.sampleRate);
				rt.recSr = args.sampleRate;
			}
			float thrLin = std::pow(10.f, clampf(paramVal(RECORD_THRESHOLD_PARAM), -60.f, 0.f) / 20.f);
			bool beatQuant = paramVal(BEAT_QUANTIZE_RECORD_PARAM) > 0.5f;
			if ((rt.recState == 1 || rt.recState == 2) && recConn && std::fabs(recIn) >= thrLin) {
				if (beatQuant)
					rt.recBuf.clear(); // quantize ignores overdub seed (fresh take)
				int preN = (int) rt.preBuf.size();
				if (preN > 0 && rt.preCount > 0) {
					int startIdx = rt.preIdx - rt.preCount;
					for (int i = 0; i < rt.preCount; i++) {
						int idx = ((startIdx + i) % preN + preN) % preN;
						rt.recBuf.push_back(rt.preBuf[idx]);
					}
				}
				rt.recState = 3;
				rt.recSr = args.sampleRate;
				rt.recSilence = 0;
				if (beatQuant) {
					int beats = clampi((int) std::round(paramVal(RECORD_LENGTH_BEATS_PARAM)), 1, 32);
					double eff = (double) effectiveBpm();
					double srNow = args.sampleRate > 0.0 ? args.sampleRate : 44100.0;
					rt.quantTargetFrames = std::max(1LL, std::llround((double) beats * 60.0 / eff * srNow));
					rt.quantCaptured = 0;
					rt.quantLastAbove = rt.recBuf.empty() ? -1 : (int) rt.recBuf.size() - 1;
					rt.quantActive = true;
				} else {
					rt.quantActive = false;
				}
			}
			if (rt.recState == 3 && recConn) {
				rt.recBuf.push_back(recIn);
				float trimLin = thrLin * 0.5f; // threshold -6.02 dB
				if (std::fabs(recIn) >= trimLin) {
					rt.recSilence = 0;
					if (rt.quantActive)
						rt.quantLastAbove = (int) rt.recBuf.size() - 1;
				} else {
					rt.recSilence++;
				}
				if (beatQuant && rt.quantActive) {
					rt.quantCaptured++;
					if (rt.quantCaptured >= rt.quantTargetFrames) {
						bool wasAuto = rt.recAutoOrigin;
						commitRecording(s, true);
						if (!wasAuto && s == selectedSlot)
							params[SLOT_RECORD_PARAM].setValue(0.f);
					} else if (rt.recSilence > (int) (args.sampleRate * 0.5)) {
						if (rt.quantLastAbove >= 0 && rt.quantLastAbove + 1 < (int) rt.recBuf.size())
							rt.recBuf.resize((size_t) rt.quantLastAbove + 1);
						bool wasAuto = rt.recAutoOrigin;
						commitRecording(s, true);
						if (!wasAuto && s == selectedSlot)
							params[SLOT_RECORD_PARAM].setValue(0.f);
					}
				} else if (rt.recAutoOrigin && rt.recSilence > (int) (args.sampleRate * 0.5)) {
					commitRecording(s);
				}
			}
		}

		float trigV = sanitizef(inputs[slotInputId(s, SLOT_TRIGGER_IN)].getVoltage(0));
		bool triggerEdge = rt.trigger.process(trigV);
		bool gateHighNow = trigV >= 1.f;
		bool gateLevelEdge = gateHighNow && !rt.prevGateLevel;
		rt.prevGateLevel = gateHighNow;
		// Polyphony amendment: assigned poly notes join the same trigger path.
		bool polyEdge = rt.polyEdgeNow;
		rt.polyEdgeNow = false;
		bool polyHigh = rt.polyAssigned && rt.polyChannel >= 0 && rt.polyChannel < 16 && polyGateHigh[rt.polyChannel];
		bool polyGateLevelEdge = polyHigh && !rt.prevPolyGateLevel;
		rt.prevPolyGateLevel = polyHigh;
		// Buttons/groups/MIDI amendment: toggles and group sources join the same path.
		bool btnLevel = paramVal(SLOT1_BUTTON_PARAM + s) > 0.5f;
		bool grpToggleLvl = false, grpCvLvl = false, grpMidiLvl = false, grpRise = false;
		for (int g = 0; g < 8; g++) {
			if (!(groupMask[s] & (1 << g)))
				continue;
			grpToggleLvl = grpToggleLvl || groupToggleLevel[g];
			grpCvLvl = grpCvLvl || groupCvHigh[g];
			grpMidiLvl = grpMidiLvl || midiNoteHeld[36 + g];
			grpRise = grpRise || groupEdgeNow[g];
		}
		bool toggleLevel = btnLevel || grpToggleLvl;
		bool toggleRise = toggleLevel && !rt.prevToggleLevel;
		bool toggleFall = !toggleLevel && rt.prevToggleLevel;
		rt.prevToggleLevel = toggleLevel;
		bool midiEdgeSlot = midiSlotEdge[s];
		bool midiHeldSlot = midiNoteHeld[44 + s] || grpMidiLvl;
		bool patEdge = rt.patTriggerNow;
		rt.patTriggerNow = false;
		bool riseNow = triggerEdge || polyEdge || toggleRise || grpRise || midiEdgeSlot;
		bool levelNow = gateHighNow || polyHigh || toggleLevel || grpCvLvl || midiHeldSlot;
		bool levelRise = levelNow && !rt.prevLevelNow;
		rt.prevLevelNow = levelNow;
		bool effGateHigh = levelNow;
		if (riseNow || patEdge || (toggleFall && storedPlayMode[s] == 1)) {
			for (int p = 0; p < PROCS; p++)
				processors[s][p].retrigger();
		}
		else if ((gateLevelEdge || polyGateLevelEdge || levelRise) && storedPlayMode[s] == 2) {
			// Gate-mode level rise (gate defines high at >=1 V) even when the
			// Schmitt trigger has not reset because the low stayed above 0 V.
			for (int p = 0; p < PROCS; p++)
				processors[s][p].retrigger();
		}

		bool live = inputs[slotInputId(s, SLOT_AUDIO_IN)].isConnected();
		float srcL = 0.f, srcR = 0.f;
		if (live) {
			float v = sanitizef(inputs[slotInputId(s, SLOT_AUDIO_IN)].getVoltage(0));
			if (rt.recState == 3 && !(paramVal(INPUT_MONITORING_PARAM) > 0.5f))
				v = 0.f;
			srcL = srcR = v;
		}
		else {
			int mode = clampi(storedPlayMode[s], 0, 2);
			if (sliceDirty[s])
				recomputeSlices(s);
			double framesD = buf ? (double) buf->frames() : 0.0;
			auto liveSliceStart = [&]() -> int {
				if (storedSliceMode[s] == 0)
					return -1;
				bool pitchPresent = inputs[slotInputId(s, SLOT_PITCH_CV_IN)].isConnected() || rt.polyAssigned;
				float pv = inputs[slotInputId(s, SLOT_PITCH_CV_IN)].isConnected() ? sanitizef(inputs[slotInputId(s, SLOT_PITCH_CV_IN)].getVoltage(0)) : rt.polyPitchV;
				return selectLiveSlice(s, pitchPresent, pv);
			};
			auto startPatRegion = [&]() {
				int sl = -1;
				if (storedSliceMode[s] != 0) {
					int cnt = slicePoints[s].size() >= 2 ? (int) slicePoints[s].size() - 1 : 0;
					sl = cnt > 0 ? clampi(rt.patTrigSlice, 0, cnt - 1) : -1;
				}
				bool revEff = storedReverse[s] ^ rt.patTrigRev;
				startRegion(s, revEff, sl, framesD);
				rt.patActive = true;
				rt.patVol = clampf(rt.patTrigVol, 0.f, 1.f);
				rt.patPitchAdd = clampf(rt.patTrigPitch, -24.f, 24.f);
				rt.patRepeatsLeft = std::max(0, rt.patTrigRepeat - 1);
			};
			if (patEdge && buf) {
				startPatRegion();
			} else if (mode == 0) {
				if (riseNow && buf) {
					int sl = liveSliceStart();
					startRegion(s, storedReverse[s], sl, framesD);
					rt.patActive = false;
				}
			} else if (mode == 1) {
				if (riseNow && buf) {
					if (rt.loopOn && !rt.patActive) {
						rt.loopOn = false;
						rt.playing = false;
						rt.position = 0.0;
					} else if (!rt.patActive) {
						int sl = liveSliceStart();
						startRegion(s, storedReverse[s], sl, framesD);
						rt.loopOn = true;
					}
				}
				else if (toggleFall && buf && rt.loopOn && !rt.patActive) {
					rt.loopOn = false;
					rt.playing = false;
					rt.position = 0.0;
				}
			} else {
				if (effGateHigh && !rt.sampleGatePrev && buf && !rt.patActive) {
					int sl = liveSliceStart();
					startRegion(s, storedReverse[s], sl, framesD);
				}
				if (!effGateHigh && !rt.patActive) {
					rt.playing = false;
					rt.position = 0.0;
				}
				rt.sampleGatePrev = effGateHigh;
			}

			if (buf && buf->loaded() && rt.playing) {
				float pcv = inputs[slotInputId(s, SLOT_PITCH_CV_IN)].isConnected() ? sanitizef(inputs[slotInputId(s, SLOT_PITCH_CV_IN)].getVoltage(0)) : (rt.polyAssigned ? rt.polyPitchV : 0.f);
				float semis = clampf((float) storedPitch[s] + pcv * 12.f + (rt.patActive ? rt.patPitchAdd : 0.f), -48.f, 48.f);
				double engineSr = args.sampleRate > 0.0 ? args.sampleRate : 44100.0;
				double pitchRate = std::pow(2.0, (double) semis / 12.0);
				double speedMult = storedLink[s] ? 1.0 : 0.25 * std::pow(16.0, (double) clampf(storedSpeed[s], 0.f, 1.f));
				double adv = ((double) buf->sampleRate / engineSr) * pitchRate * speedMult;
				if (!std::isfinite(adv) || adv < 0.0)
					adv = 0.0;
				double frames = (double) buf->frames();
				double lo = rt.curLo, hi = rt.curHi;
				if (!(hi > lo) || hi > frames) {
					lo = 0.0;
					hi = frames;
				}
				// Loop Tempo Sync amendment: in free loop modes (not
				// pattern playback), fit the region to whole tempo steps.
				if (storedLoopSync[s] && !rt.patActive && mode != 0 && hi > lo) {
					static const double syncPpb[8] = {1, 2, 3, 4, 6, 8, 12, 16};
					static const int syncStepsLut[7] = {1, 2, 4, 8, 16, 32, 64};
					double stepSec;
					if (tempoSource.validNow(time) && tempoSource.lastInterval > 0.0) {
						stepSec = tempoSource.lastInterval;
					} else {
						int div = clampi((int) std::round(paramVal(TEMPO_CLOCK_DIVISION_PARAM)), 0, 7);
						stepSec = 60.0 / (effectiveBpm() * syncPpb[div]);
					}
					double steps = (double) syncStepsLut[clampi(storedLoopSyncSteps[s], 0, 6)];
					double fitAdv = (hi - lo) / std::max(1.0, steps * stepSec * engineSr);
					adv = (loopSyncPitchMode == 1) ? fitAdv * pitchRate : fitAdv;
					if (!std::isfinite(adv) || adv < 0.0)
						adv = 0.0;
				}
				double readPosD = std::min(std::max(rt.position, 0.0), std::max(0.0, frames - 1.0));
				srcL = cubicInterp(buf->left, readPosD);
				srcR = cubicInterp(buf->right, readPosD);
				// Loop-region edge fades (not whole-sample one-shots).
				if (storedLoopXfade[s] > 0.f && !(mode == 0 && rt.curSlice < 0)) {
					double xf = clampf(storedLoopXfade[s], 0.f, 0.5f) * (hi - lo);
					if (xf > 0.0) {
						double g1 = clampf((float) ((readPosD - lo) / xf), 0.f, 1.f);
						double g2 = clampf((float) ((hi - readPosD) / xf), 0.f, 1.f);
						double g = std::min(g1, g2);
						srcL = (float) (srcL * g);
						srcR = (float) (srcR * g);
					}
				}
				if (rt.patActive) {
					srcL *= rt.patVol;
					srcR *= rt.patVol;
				}
				double dir = rt.curReverse ? -1.0 : 1.0;
				double np = rt.position + dir * adv;
				bool repeatRestart = false;
				if (dir > 0.0) {
					while (np >= hi) {
						if (rt.patActive && rt.patRepeatsLeft > 0) {
							rt.patRepeatsLeft--;
							np = lo + (np - hi);
							repeatRestart = true;
							continue;
						}
						if (mode == 0 || rt.patActive) {
							rt.playing = false;
							rt.position = lo;
							rt.patActive = false;
							np = lo;
						} else {
							double len = hi - lo;
							np = len > 0.0 ? lo + std::fmod(np - lo, len) : lo;
						}
						break;
					}
				} else {
					while (np < lo) {
						if (rt.patActive && rt.patRepeatsLeft > 0) {
							rt.patRepeatsLeft--;
							np = hi - (lo - np);
							repeatRestart = true;
							continue;
						}
						if (mode == 0 || rt.patActive) {
							rt.playing = false;
							rt.position = lo;
							rt.patActive = false;
							np = lo;
						} else {
							double len = hi - lo;
							double rel = len > 0.0 ? std::fmod(hi - np, len) : 0.0;
							np = hi - rel;
							if (np >= hi)
								np = hi - 1e-6;
						}
						break;
					}
				}
				if (rt.playing)
					rt.position = np;
				if (repeatRestart) {
					for (int p = 0; p < PROCS; p++)
						processors[s][p].retrigger();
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

		float lvl = dbToLinear(clampf(storedLevelDb[s], -90.f, 90.f));
		float pan = clampf(storedPan[s], -1.f, 1.f);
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

		processPoly();
		processMidi(args.frame);
		processGroups();
		processPatterns(tempoEdge);

		// Manual record toggle (selected slot): rise arms, fall commits.
		{
			bool recSw = paramVal(SLOT_RECORD_PARAM) > 0.5f;
			if (recSw && !prevRecordParam) {
				int s = selectedSlot;
				if (runtime[s].recState == 0) {
					runtime[s].recState = 1;
					runtime[s].recAutoOrigin = false;
					runtime[s].recSilence = 0;
					runtime[s].recBuf.clear();
					seedOverdub(s, args.sampleRate);
					runtime[s].recSr = args.sampleRate;
					recSlotManual = s;
				}
			}
			if (!recSw && prevRecordParam) {
				int s = recSlotManual;
				if (s >= 0 && (runtime[s].recState == 1 || runtime[s].recState == 3))
					commitRecording(s);
				recSlotManual = -1;
			}
			prevRecordParam = recSw;
		}

		float busAL = 0.f, busAR = 0.f, busBL = 0.f, busBR = 0.f;
		float xfAL = 0.f, xfAR = 0.f, xfBL = 0.f, xfBR = 0.f;
		int xfA = xfSlotA() - 1;
		int xfB = xfSlotB() - 1;
		bool xfOn = xfActive();
		for (int s = 0; s < SLOTS; s++) {
			if (xfOn && s == xfA) {
				processSlot(s, args, xfAL, xfAR);
			} else if (xfOn && s == xfB) {
				processSlot(s, args, xfBL, xfBR);
			} else if (s < 8) {
				processSlot(s, args, busAL, busAR);
			} else {
				processSlot(s, args, busBL, busBR);
			}
		}

		for (int s = 0; s < SLOTS; s++) midiSlotEdge[s] = false;
		for (int g = 0; g < 8; g++) midiGroupEdge[g] = false;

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

		// Global slot crossfade (post-effects, post slot level/pan)
		if (xfOn) {
			float x = clampf(xfPosTarget(), 0.f, 1.f);
			float gA = 1.f - x;
			float gB = x;
			masterL += xfAL * gA + xfBL * gB;
			masterR += xfAR * gA + xfBR * gB;
		}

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

	std::string missingSampleName(int s) const {
		if (!sampleRelativePaths[s].empty()) return sjBasename(sampleRelativePaths[s]);
		if (!samplePaths[s].empty()) return sjBasename(samplePaths[s]);
		return "sample";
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
		if (!samplePaths[s].empty() || !sampleRelativePaths[s].empty()) {
			return string::f("Slot %02d: Missing sample: %s | %s", s + 1, truncateName(missingSampleName(s)).c_str(), fxSummaryLocked(s).c_str());
		}
		return string::f("Slot %02d: No sample loaded | %s", s + 1, fxSummaryLocked(s).c_str());
	}

	std::string loadMenuLabel(int s) {
		std::shared_ptr<DecodedSample> buf;
		std::string relPath;
		std::string absPath;
		try {
			std::lock_guard<std::recursive_mutex> lock(dataMutex);
			buf = sampleBuffers[s];
			relPath = sampleRelativePaths[s];
			absPath = samplePaths[s];
		} catch (...) {
			// Never throw into menu building (RackAccess catches exceptions).
		}
		char prefix[32];
		std::snprintf(prefix, sizeof(prefix), "Slot %02d: ", s + 1);
		if (buf && buf->loaded())
			return string::f("%s%s (replace...)", prefix, buf->name.c_str());
		std::string missing = !relPath.empty() ? sjBasename(relPath) : (!absPath.empty() ? sjBasename(absPath) : std::string());
		if (!missing.empty())
			return string::f("%s%s (missing...)", prefix, missing.c_str());
		return string::f("%sLoad sample...", prefix);
	}

	bool slotEmptyForClear(int s) {
		try {
			std::lock_guard<std::recursive_mutex> lock(dataMutex);
			bool loaded = sampleBuffers[s] && sampleBuffers[s]->loaded();
			return !loaded && samplePaths[s].empty() && sampleRelativePaths[s].empty();
		} catch (...) {
			return false;
		}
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
		sampleRelativePaths[slot].clear(); // refreshed on save when patch path is known
		sliceDirty[slot] = true;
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
		sampleRelativePaths[slot].clear();
		sliceDirty[slot] = true;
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
		polyRouting = 0;
		groupToggleMode = 0;
		for (int s = 0; s < SLOTS; s++) {
			storedPitch[s] = 0;
			storedPlayMode[s] = 0;
			storedLevelDb[s] = 0.f;
			storedPan[s] = 0.f;
			storedSpeed[s] = 0.5f;
			storedLink[s] = false;
			storedReverse[s] = false;
			storedLoopStart[s] = 0.f;
			storedLoopEnd[s] = 1.f;
			storedLoopXfade[s] = 0.f;
			storedSliceCount[s] = 16;
			storedSliceMode[s] = 0;
			storedPatternOn[s] = false;
			storedPatternLen[s] = 16;
			for (int st = 0; st < 64; st++) {
				PatStep d;
				d.slice = st % 16;
				pattern[s][st] = d;
			}
			sliceDirty[s] = true;
			sampleBuffers[s].reset();
			samplePaths[s].clear();
			sampleRelativePaths[s].clear();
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
		for (int ch = 0; ch < 16; ch++) { polyGateTrig[ch].reset(); polyGateHigh[ch] = false; polyGateEdge[ch] = false; }
		for (int g = 0; g < 8; g++) { groupCvTrig[g].reset(); groupCvHigh[g] = false; groupCvEdge[g] = false; prevGroupToggle[g] = false; groupToggleLevel[g] = false; groupHighNow[g] = false; groupEdgeNow[g] = false; midiGroupEdge[g] = false; }
		for (int n = 0; n < 128; n++) midiNoteHeld[n] = false;
		for (int s = 0; s < SLOTS; s++) midiSlotEdge[s] = false;
		lastTempoDivision = -1;
		transientActive = false;
		transientText.clear();
		initSmoothedToTargets();
	}

	void onReset() override {
		resetAllDefaults();
	}

	void ensurePortableSamplePathsForSave() {
		const std::string patchDir = sjPatchDir();
		if (patchDir.empty()) return;
		const std::string samplesDir = sjJoin(patchDir, "Samples");
		// Create Samples dir if needed.
		system::createDirectories(samplesDir);

		for (int s = 0; s < SLOTS; s++) {
			std::string absPath = samplePaths[s];
			std::string relPath = sampleRelativePaths[s];
			auto buf = sampleBuffers[s];

			// Determine best source absolute path.
			std::string source = absPath;
			if (buf && buf->loaded() && !buf->path.empty())
				source = buf->path;
			if (source.empty() && !relPath.empty()) {
				std::string resolved = sjJoin(patchDir, relPath);
				if (sjFileExists(resolved)) source = resolved;
			}

			if (source.empty())
				continue; // nothing to copy; keep whatever rel/abs we have

			// If source is already inside this patch's Samples folder, just store relative.
			{
				std::string samplesPrefix = samplesDir + "/";
				if (source.rfind(samplesPrefix, 0) == 0) {
					sampleRelativePaths[s] = std::string("Samples/") + source.substr(samplesPrefix.size());
					if (samplePaths[s].empty()) samplePaths[s] = source;
					continue;
				}
			}

			if (!sjFileExists(source)) {
				// Can't copy missing source; keep existing paths.
				if (samplePaths[s].empty() && !source.empty()) samplePaths[s] = source;
				continue;
			}

			std::string base = sjBasename(source);
			if (base.empty()) base = string::f("slot_%02d.wav", s + 1);
			std::string dest = sjJoin(samplesDir, base);
			std::string destBase = base;

			// If destination exists but is a different source, disambiguate.
			if (sjFileExists(dest) && !sjSamePath(dest, source)) {
				// Same filename but different file: add stable hash of source path.
				std::string hash = sjShortHash(source);
				std::size_t dot = base.find_last_of('.');
				std::string stem = (dot == std::string::npos) ? base : base.substr(0, dot);
				std::string ext = (dot == std::string::npos) ? std::string() : base.substr(dot);
				destBase = stem + "__" + hash + ext;
				dest = sjJoin(samplesDir, destBase);
				// If disambiguated name exists but is same source, ok; if different, add slot to be safe.
				if (sjFileExists(dest) && !sjSamePath(dest, source)) {
					destBase = stem + "__" + hash + string::f("_s%02d", s + 1) + ext;
					dest = sjJoin(samplesDir, destBase);
				}
			}

			bool ok = true;
			if (!sjFileExists(dest)) {
				ok = sjCopyFile(source, dest);
			}
			if (ok) {
				sampleRelativePaths[s] = std::string("Samples/") + destBase;
				if (samplePaths[s].empty()) samplePaths[s] = source;
				// Keep absolute as original source (fallback), not the copy.
			} else {
				// Copy failed; keep absolute fallback.
				if (samplePaths[s].empty()) samplePaths[s] = source;
			}
		}
	}

	json_t* dataToJson() override {
		std::lock_guard<std::recursive_mutex> lock(dataMutex);
		syncEditorParams();
		ensurePortableSamplePathsForSave();
		json_t* rootJ = json_object();
		json_object_set_new(rootJ, "curve", json_integer(curve));
		json_object_set_new(rootJ, "panLaw", json_integer(panLaw));
		json_object_set_new(rootJ, "polyRouting", json_integer(polyRouting));
		json_t* tgJ = json_array();
		for (int s = 0; s < SLOTS; s++)
			json_array_append_new(tgJ, json_integer(groupMask[s]));
		json_object_set_new(rootJ, "triggerGroups", tgJ);
		json_object_set_new(rootJ, "groupToggleMode", json_integer(groupToggleMode));
		json_object_set_new(rootJ, "loopSyncPitchMode", json_integer(loopSyncPitchMode));
		if (auto* mj = midiInput.toJson())
			json_object_set_new(rootJ, "midiInput", mj);
		json_object_set_new(rootJ, "midiInChannel", json_integer(midiInChannel));

		json_t* pathsJ = json_array();
		json_t* relPathsJ = json_array();
		json_t* pitchJ = json_array();
		json_t* modeJ = json_array();
		json_t* lvlJ = json_array();
		json_t* panJ = json_array();
		for (int s = 0; s < SLOTS; s++) {
			json_array_append_new(pathsJ, json_string(samplePaths[s].c_str()));
			json_array_append_new(relPathsJ, json_string(sampleRelativePaths[s].c_str()));
			json_array_append_new(pitchJ, json_integer(storedPitch[s]));
			json_array_append_new(modeJ, json_integer(storedPlayMode[s]));
			json_array_append_new(lvlJ, json_real(storedLevelDb[s]));
			json_array_append_new(panJ, json_real(storedPan[s]));
		}
		json_object_set_new(rootJ, "samplePaths", pathsJ);
		json_object_set_new(rootJ, "sampleRelativePaths", relPathsJ);
		json_object_set_new(rootJ, "slotPitch", pitchJ);
		json_object_set_new(rootJ, "slotPlayMode", modeJ);
		json_object_set_new(rootJ, "slotLevelDb", lvlJ);
		json_object_set_new(rootJ, "slotPan", panJ);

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
		json_t* spdJ = json_array();
		json_t* lnkJ = json_array();
		json_t* revJ = json_array();
		json_t* lsJ = json_array();
		json_t* leJ = json_array();
		json_t* lxJ = json_array();
		json_t* scJ = json_array();
		json_t* smJ = json_array();
		json_t* ponJ = json_array();
		json_t* plenJ = json_array();
		json_t* lsyncJ = json_array();
		json_t* llenJ = json_array();
		for (int s = 0; s < SLOTS; s++) {
			json_array_append_new(spdJ, json_real(storedSpeed[s]));
			json_array_append_new(lnkJ, json_integer(storedLink[s] ? 1 : 0));
			json_array_append_new(revJ, json_integer(storedReverse[s] ? 1 : 0));
			json_array_append_new(lsJ, json_real(storedLoopStart[s]));
			json_array_append_new(leJ, json_real(storedLoopEnd[s]));
			json_array_append_new(lxJ, json_real(storedLoopXfade[s]));
			json_array_append_new(scJ, json_integer(storedSliceCount[s]));
			json_array_append_new(smJ, json_integer(storedSliceMode[s]));
			json_array_append_new(ponJ, json_integer(storedPatternOn[s] ? 1 : 0));
			json_array_append_new(plenJ, json_integer(storedPatternLen[s]));
			json_array_append_new(lsyncJ, json_integer(storedLoopSync[s] ? 1 : 0));
			json_array_append_new(llenJ, json_integer(storedLoopSyncSteps[s]));
		}
		json_object_set_new(rootJ, "slotSpeed", spdJ);
		json_object_set_new(rootJ, "slotLink", lnkJ);
		json_object_set_new(rootJ, "slotReverse", revJ);
		json_object_set_new(rootJ, "loopStart", lsJ);
		json_object_set_new(rootJ, "loopEnd", leJ);
		json_object_set_new(rootJ, "loopXfade", lxJ);
		json_object_set_new(rootJ, "sliceCount", scJ);
		json_object_set_new(rootJ, "sliceMode", smJ);
		json_object_set_new(rootJ, "patternOn", ponJ);
		json_object_set_new(rootJ, "patternLen", plenJ);
		json_object_set_new(rootJ, "loopSync", lsyncJ);
		json_object_set_new(rootJ, "loopSyncSteps", llenJ);
		json_t* patJ = json_array();
		for (int s = 0; s < SLOTS; s++) {
			json_t* stepsJ = json_array();
			for (int st = 0; st < 64; st++) {
				const PatStep& p = pattern[s][st];
				json_t* one = json_array();
				json_array_append_new(one, json_integer(p.slice));
				json_array_append_new(one, json_real(p.pitch));
				json_array_append_new(one, json_real(p.volume));
				json_array_append_new(one, json_integer(p.reverse ? 1 : 0));
				json_array_append_new(one, json_integer(p.repeat));
				json_array_append_new(one, json_real(p.probability));
				json_array_append_new(one, json_integer(p.mute ? 1 : 0));
				json_array_append_new(stepsJ, one);
			}
			json_array_append_new(patJ, stepsJ);
		}
		json_object_set_new(rootJ, "patterns", patJ);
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
		json_t* polyRJ = json_object_get(rootJ, "polyRouting");
		if (polyRJ && json_is_number(polyRJ))
			polyRouting = clampi((int) std::round(json_number_value(polyRJ)), 0, 1);
		json_t* tgJ = json_object_get(rootJ, "triggerGroups");
		for (int s = 0; s < SLOTS; s++) {
			json_t* v = (tgJ && json_is_array(tgJ)) ? json_array_get(tgJ, s) : nullptr;
			groupMask[s] = (v && json_is_number(v)) ? clampi((int) std::round(json_number_value(v)), 0, 65535) : 0;
		}
		json_t* gtmJ = json_object_get(rootJ, "groupToggleMode");
		if (gtmJ && json_is_number(gtmJ))
			groupToggleMode = clampi((int) std::round(json_number_value(gtmJ)), 0, 1);
		json_t* lspJ = json_object_get(rootJ, "loopSyncPitchMode");
		if (lspJ && json_is_number(lspJ))
			loopSyncPitchMode = clampi((int) std::round(json_number_value(lspJ)), 0, 1);
		if (auto* mj = json_object_get(rootJ, "midiInput"))
			midiInput.fromJson(mj);
		json_t* micJ = json_object_get(rootJ, "midiInChannel");
		if (micJ && json_is_number(micJ))
			midiInChannel = clampi((int) std::round(json_number_value(micJ)), 0, 16);

		json_t* pathsJ = json_object_get(rootJ, "samplePaths");
		json_t* relPathsJ = json_object_get(rootJ, "sampleRelativePaths");
		for (int s = 0; s < SLOTS; s++) {
			samplePaths[s].clear();
			sampleRelativePaths[s].clear();
			if (pathsJ && json_is_array(pathsJ)) {
				json_t* v = json_array_get(pathsJ, s);
				if (v && json_is_string(v) && json_string_value(v))
					samplePaths[s] = json_string_value(v);
			}
			if (relPathsJ && json_is_array(relPathsJ)) {
				json_t* v = json_array_get(relPathsJ, s);
				if (v && json_is_string(v) && json_string_value(v))
					sampleRelativePaths[s] = json_string_value(v);
			}
		}
		json_t* pitchJ = json_object_get(rootJ, "slotPitch");
		json_t* modeJ = json_object_get(rootJ, "slotPlayMode");
		json_t* lvlArrJ = json_object_get(rootJ, "slotLevelDb");
		json_t* panArrJ = json_object_get(rootJ, "slotPan");
		for (int s = 0; s < SLOTS; s++) {
			storedPitch[s] = getIntVal(pitchJ, s, 0, -24, 24);
			storedPlayMode[s] = getIntVal(modeJ, s, 0, 0, 2);
			storedLevelDb[s] = lvlArrJ ? getFloatVal(lvlArrJ, s, 0.f, -90.f, 90.f) : 0.f;
			storedPan[s] = panArrJ ? getFloatVal(panArrJ, s, 0.f, -1.f, 1.f) : 0.f;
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
		for (int s = 0; s < SLOTS; s++) {
			storedSpeed[s] = getFloatVal(json_object_get(rootJ, "slotSpeed"), s, 0.5f, 0.f, 1.f);
			storedLink[s] = getIntVal(json_object_get(rootJ, "slotLink"), s, 0, 0, 1) > 0;
			storedReverse[s] = getIntVal(json_object_get(rootJ, "slotReverse"), s, 0, 0, 1) > 0;
			storedLoopStart[s] = getFloatVal(json_object_get(rootJ, "loopStart"), s, 0.f, 0.f, 1.f);
			storedLoopEnd[s] = getFloatVal(json_object_get(rootJ, "loopEnd"), s, 1.f, 0.f, 1.f);
			storedLoopXfade[s] = getFloatVal(json_object_get(rootJ, "loopXfade"), s, 0.f, 0.f, 1.f);
			storedSliceCount[s] = getIntVal(json_object_get(rootJ, "sliceCount"), s, 16, 2, 64);
			storedSliceMode[s] = getIntVal(json_object_get(rootJ, "sliceMode"), s, 0, 0, 3);
			storedPatternOn[s] = getIntVal(json_object_get(rootJ, "patternOn"), s, 0, 0, 1) > 0;
			storedPatternLen[s] = getIntVal(json_object_get(rootJ, "patternLen"), s, 16, 1, 64);
			storedLoopSync[s] = getIntVal(json_object_get(rootJ, "loopSync"), s, 1, 0, 1) > 0;
			storedLoopSyncSteps[s] = getIntVal(json_object_get(rootJ, "loopSyncSteps"), s, 2, 0, 6);
			sliceDirty[s] = true;
			json_t* stepsJ = nullptr;
			json_t* patJ = json_object_get(rootJ, "patterns");
			if (patJ && json_is_array(patJ))
				stepsJ = json_array_get(patJ, s);
			for (int st = 0; st < 64; st++) {
				PatStep d;
				d.slice = st % 16;
				json_t* one = (stepsJ && json_is_array(stepsJ)) ? json_array_get(stepsJ, st) : nullptr;
				auto numAt = [&](int i, float fallback) {
					if (!one || !json_is_array(one))
						return fallback;
					json_t* v = json_array_get(one, i);
					return (v && json_is_number(v) && std::isfinite((float) json_number_value(v))) ? (float) json_number_value(v) : fallback;
				};
				d.slice = clampi((int) std::round(numAt(0, (float) (st % 16))), 0, 63);
				d.pitch = clampf(numAt(1, 0.f), -24.f, 24.f);
				d.volume = clampf(numAt(2, 1.f), 0.f, 1.f);
				d.reverse = numAt(3, 0.f) > 0.5f;
				d.repeat = clampi((int) std::round(numAt(4, 1.f)), 1, 8);
				d.probability = clampf(numAt(5, 1.f), 0.f, 1.f);
				d.mute = numAt(6, 0.f) > 0.5f;
				pattern[s][st] = d;
			}
		}
	}

	void dataFromJson(json_t* rootJ) override {
		std::string absPaths[SLOTS];
		std::string relPaths[SLOTS];
		{
			std::lock_guard<std::recursive_mutex> lock(dataMutex);
			curve = 0;
			panLaw = 0;
			polyRouting = 0;
			groupToggleMode = 0;
			for (int s = 0; s < SLOTS; s++) {
				storedPitch[s] = 0;
				storedPlayMode[s] = 0;
				storedLevelDb[s] = 0.f;
				storedPan[s] = 0.f;
				samplePaths[s].clear();
				sampleRelativePaths[s].clear();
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
		for (int ch = 0; ch < 16; ch++) { polyGateTrig[ch].reset(); polyGateHigh[ch] = false; polyGateEdge[ch] = false; }
		for (int g = 0; g < 8; g++) { groupCvTrig[g].reset(); groupCvHigh[g] = false; groupCvEdge[g] = false; prevGroupToggle[g] = false; groupToggleLevel[g] = false; groupHighNow[g] = false; groupEdgeNow[g] = false; midiGroupEdge[g] = false; }
		for (int n = 0; n < 128; n++) midiNoteHeld[n] = false;
		for (int s = 0; s < SLOTS; s++) midiSlotEdge[s] = false;
			lastTempoDivision = -1;
			transientActive = false;
			transientText.clear();
			for (int s = 0; s < SLOTS; s++) {
				absPaths[s] = samplePaths[s];
				relPaths[s] = sampleRelativePaths[s];
			}
		}

		// Decode outside the data lock so patch loads do not stall the
		// audio thread; swap the finished buffers in under lock below.
		std::shared_ptr<DecodedSample> decoded[SLOTS];
		const std::string patchDir = sjPatchDir();
		for (int s = 0; s < SLOTS; s++) {
			std::vector<std::string> candidates;
			if (!relPaths[s].empty() && !patchDir.empty())
				candidates.push_back(sjJoin(patchDir, relPaths[s]));
			if (!absPaths[s].empty())
				candidates.push_back(absPaths[s]);
			for (size_t ci = 0; ci < candidates.size(); ci++) {
				const std::string& cand = candidates[ci];
				if (cand.empty()) continue;
				bool dup = false;
				for (size_t cj = 0; cj < ci; cj++) { if (candidates[cj] == cand) { dup = true; break; } }
				if (dup) continue;
				if (cand.empty()) continue;
				SampleDecodeFailure failure = SampleDecodeFailure::None;
				std::shared_ptr<DecodedSample> buf;
				if (decodeWavFile(cand, buf, failure) && buf) {
					decoded[s] = buf;
					break;
				}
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

	// Read-only status display: never become Rack's selected widget, because
	// while a ui::TextField is selected RackAccess disables its keyboard
	// commands, including Command+Enter for the module menu.
	void onButton(const ButtonEvent& e) override {
		if (e.button == GLFW_MOUSE_BUTTON_LEFT) {
			// Consuming with a NULL target makes EventState clear selectedWidget.
			e.consume(NULL);
			return;
		}
		if (e.button == GLFW_MOUSE_BUTTON_RIGHT && e.action == GLFW_PRESS) {
			// Right-clicking a read-only status display opens the module menu.
			if (ModuleWidget* mw = getAncestorOfType<ModuleWidget>()) {
				if (mw->module) {
					mw->createContextMenu();
					e.consume(this);
					return;
				}
			}
		}
		ui::TextField::onButton(e);
	}

	void onSelectKey(const SelectKeyEvent& e) override {
		// If this field was selected earlier, restore the module menu shortcut.
		bool menuKey = (e.key == GLFW_KEY_ENTER || e.key == GLFW_KEY_KP_ENTER)
			&& ((e.mods & RACK_MOD_MASK) == RACK_MOD_CTRL
#if defined ARCH_MAC
				|| (e.mods & RACK_MOD_MASK) == GLFW_MOD_CONTROL
#endif
			);
		if (e.action == GLFW_PRESS && menuKey) {
			APP->event->setSelectedWidget(NULL);
			if (ModuleWidget* mw = getAncestorOfType<ModuleWidget>())
				mw->createContextMenu();
			e.consume(this);
			return;
		}
		ui::TextField::onSelectKey(e);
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

		// Selected slot editor (contiguous for RackAccess tab order)
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(722.f, 74.f), module, SampleJockey::SLOT_SELECT_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(782.f, 74.f), module, SampleJockey::SLOT_PITCH_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(842.f, 74.f), module, SampleJockey::SLOT_PLAY_MODE_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(Vec(902.f, 74.f), module, SampleJockey::SLOT_LEVEL_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(Vec(962.f, 74.f), module, SampleJockey::SLOT_PAN_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(Vec(712.f, 110.f), module, SampleJockey::SLOT_SPEED_PARAM));
		addParam(createParamCentered<CKSS>(Vec(764.f, 110.f), module, SampleJockey::SLOT_LINK_PARAM));
		addParam(createParamCentered<CKSS>(Vec(816.f, 110.f), module, SampleJockey::SLOT_REVERSE_PARAM));
		// Loop group
		addParam(createParamCentered<RoundBlackKnob>(Vec(868.f, 110.f), module, SampleJockey::SLOT_LOOP_START_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(Vec(920.f, 110.f), module, SampleJockey::SLOT_LOOP_END_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(Vec(972.f, 110.f), module, SampleJockey::SLOT_LOOP_XFADE_PARAM));
		addParam(createParamCentered<CKSS>(Vec(868.f, 270.f), module, SampleJockey::SLOT_LOOP_SYNC_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(920.f, 270.f), module, SampleJockey::SLOT_LOOP_LENGTH_PARAM));
		// Slice group
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(712.f, 150.f), module, SampleJockey::SLOT_SLICE_COUNT_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(764.f, 150.f), module, SampleJockey::SLOT_SLICE_MODE_PARAM));
		// Record/pattern group
		addParam(createParamCentered<CKSS>(Vec(816.f, 150.f), module, SampleJockey::SLOT_RECORD_PARAM));
		addParam(createParamCentered<CKSS>(Vec(868.f, 150.f), module, SampleJockey::SLOT_PATTERN_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(920.f, 150.f), module, SampleJockey::SLOT_PATTERN_LENGTH_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(972.f, 150.f), module, SampleJockey::RECORD_LENGTH_BEATS_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(Vec(712.f, 190.f), module, SampleJockey::RECORD_THRESHOLD_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(Vec(764.f, 190.f), module, SampleJockey::TRANSIENT_THRESHOLD_PARAM));
		addParam(createParamCentered<CKSS>(Vec(816.f, 190.f), module, SampleJockey::OVERDUB_PARAM));
		addParam(createParamCentered<CKSS>(Vec(868.f, 190.f), module, SampleJockey::INPUT_MONITORING_PARAM));
		addParam(createParamCentered<CKSS>(Vec(920.f, 190.f), module, SampleJockey::AUTO_RECORD_PARAM));
		addParam(createParamCentered<CKSS>(Vec(972.f, 190.f), module, SampleJockey::BEAT_QUANTIZE_RECORD_PARAM));
		// Step group
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(712.f, 230.f), module, SampleJockey::STEP_SELECT_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(764.f, 230.f), module, SampleJockey::STEP_SLICE_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(Vec(816.f, 230.f), module, SampleJockey::STEP_PITCH_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(Vec(868.f, 230.f), module, SampleJockey::STEP_VOLUME_PARAM));
		addParam(createParamCentered<CKSS>(Vec(920.f, 230.f), module, SampleJockey::STEP_REVERSE_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(712.f, 270.f), module, SampleJockey::STEP_REPEAT_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(Vec(764.f, 270.f), module, SampleJockey::STEP_PROBABILITY_PARAM));
		addParam(createParamCentered<CKSS>(Vec(816.f, 270.f), module, SampleJockey::STEP_MUTE_PARAM));

		// FX editors (selected slot)
		for (int p = 0; p < SampleJockey::PROCS; p++) {
			float y = 290.f + p * 38.f;
			addParam(createParamCentered<RoundBlackSnapKnob>(Vec(712.f, y), module, SampleJockey::fxEditorParamId(p, SampleJockey::FX_TYPE)));
			addParam(createParamCentered<RoundBlackKnob>(Vec(764.f, y), module, SampleJockey::fxEditorParamId(p, SampleJockey::FX_MIX)));
			addParam(createParamCentered<RoundBlackKnob>(Vec(816.f, y), module, SampleJockey::fxEditorParamId(p, SampleJockey::FX_EDIT1)));
			addParam(createParamCentered<RoundBlackKnob>(Vec(868.f, y), module, SampleJockey::fxEditorParamId(p, SampleJockey::FX_EDIT2)));
			addParam(createParamCentered<RoundBlackKnob>(Vec(920.f, y), module, SampleJockey::fxEditorParamId(p, SampleJockey::FX_EDIT3)));
		}

		// Group / tempo section
		addParam(createParamCentered<RoundBlackKnob>(Vec(712.f, 404.f), module, SampleJockey::GROUP_A_LEVEL_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(Vec(764.f, 404.f), module, SampleJockey::GROUP_B_LEVEL_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(Vec(816.f, 404.f), module, SampleJockey::GROUP_CROSSFADER_PARAM));
		addParam(createParamCentered<CKSSThree>(Vec(764.f, 440.f), module, SampleJockey::GROUP_CROSSFADER_CV_MODE_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(Vec(816.f, 440.f), module, SampleJockey::GROUP_CROSSFADER_CV_AMOUNT_PARAM));
		addInput(createInputCentered<PJ301MPort>(Vec(712.f, 440.f), module, SampleJockey::GROUP_CROSSFADER_CV_INPUT));
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(868.f, 404.f), module, SampleJockey::TEMPO_CLOCK_DIVISION_PARAM));
		addInput(createInputCentered<PJ301MPort>(Vec(868.f, 440.f), module, SampleJockey::TEMPO_CLOCK_INPUT));

		// Global slot crossfade (post-effects pair)
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(972.f, 404.f), module, SampleJockey::XF_SLOT_A_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(1024.f, 404.f), module, SampleJockey::XF_SLOT_B_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(Vec(1076.f, 404.f), module, SampleJockey::XF_POS_PARAM));
		addInput(createInputCentered<PJ301MPort>(Vec(972.f, 440.f), module, SampleJockey::XF_CV_INPUT));
		addParam(createParamCentered<CKSSThree>(Vec(1024.f, 440.f), module, SampleJockey::XF_CV_MODE_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(Vec(1076.f, 440.f), module, SampleJockey::XF_CV_AMOUNT_PARAM));

		// Master / global inputs
		addParam(createParamCentered<RoundBlackKnob>(Vec(712.f, 478.f), module, SampleJockey::MASTER_LEVEL_PARAM));
		addParam(createParamCentered<CKSS>(Vec(764.f, 478.f), module, SampleJockey::MASTER_MUTE_PARAM));
		addParam(createParamCentered<CKSS>(Vec(816.f, 478.f), module, SampleJockey::MASTER_PROTECTION_PARAM));
		addInput(createInputCentered<PJ301MPort>(Vec(920.f, 440.f), module, SampleJockey::POLY_PITCH_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(920.f, 478.f), module, SampleJockey::POLY_GATE_INPUT));

		// Outputs (paired)
		addOutput(createOutputCentered<PJ301MPort>(Vec(700.f, 516.f), module, SampleJockey::GROUP_A_LEFT_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(748.f, 516.f), module, SampleJockey::GROUP_A_RIGHT_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(796.f, 516.f), module, SampleJockey::GROUP_B_LEFT_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(844.f, 516.f), module, SampleJockey::GROUP_B_RIGHT_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(892.f, 516.f), module, SampleJockey::MASTER_LEFT_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(940.f, 516.f), module, SampleJockey::MASTER_RIGHT_OUTPUT));

		// Group trigger buttons + CV inputs (paired)
		addParam(createParamCentered<CKSS>(Vec(1035.f, 70.f), module, SampleJockey::GROUP1_BUTTON_PARAM));
		addInput(createInputCentered<PJ301MPort>(Vec(1075.f, 70.f), module, SampleJockey::GROUP1_CV_INPUT));
		addParam(createParamCentered<CKSS>(Vec(1115.f, 70.f), module, SampleJockey::GROUP2_BUTTON_PARAM));
		addInput(createInputCentered<PJ301MPort>(Vec(1155.f, 70.f), module, SampleJockey::GROUP2_CV_INPUT));
		addParam(createParamCentered<CKSS>(Vec(1035.f, 110.f), module, SampleJockey::GROUP3_BUTTON_PARAM));
		addInput(createInputCentered<PJ301MPort>(Vec(1075.f, 110.f), module, SampleJockey::GROUP3_CV_INPUT));
		addParam(createParamCentered<CKSS>(Vec(1115.f, 110.f), module, SampleJockey::GROUP4_BUTTON_PARAM));
		addInput(createInputCentered<PJ301MPort>(Vec(1155.f, 110.f), module, SampleJockey::GROUP4_CV_INPUT));
		addParam(createParamCentered<CKSS>(Vec(1035.f, 150.f), module, SampleJockey::GROUP5_BUTTON_PARAM));
		addInput(createInputCentered<PJ301MPort>(Vec(1075.f, 150.f), module, SampleJockey::GROUP5_CV_INPUT));
		addParam(createParamCentered<CKSS>(Vec(1115.f, 150.f), module, SampleJockey::GROUP6_BUTTON_PARAM));
		addInput(createInputCentered<PJ301MPort>(Vec(1155.f, 150.f), module, SampleJockey::GROUP6_CV_INPUT));
		addParam(createParamCentered<CKSS>(Vec(1035.f, 190.f), module, SampleJockey::GROUP7_BUTTON_PARAM));
		addInput(createInputCentered<PJ301MPort>(Vec(1075.f, 190.f), module, SampleJockey::GROUP7_CV_INPUT));
		addParam(createParamCentered<CKSS>(Vec(1115.f, 190.f), module, SampleJockey::GROUP8_BUTTON_PARAM));
		addInput(createInputCentered<PJ301MPort>(Vec(1155.f, 190.f), module, SampleJockey::GROUP8_CV_INPUT));

		// Slot play buttons (all slots)
		addParam(createParamCentered<CKSS>(Vec(1035.f, 250.f), module, SampleJockey::SLOT1_BUTTON_PARAM));
		addParam(createParamCentered<CKSS>(Vec(1115.f, 250.f), module, SampleJockey::SLOT2_BUTTON_PARAM));
		addParam(createParamCentered<CKSS>(Vec(1035.f, 282.f), module, SampleJockey::SLOT3_BUTTON_PARAM));
		addParam(createParamCentered<CKSS>(Vec(1115.f, 282.f), module, SampleJockey::SLOT4_BUTTON_PARAM));
		addParam(createParamCentered<CKSS>(Vec(1035.f, 314.f), module, SampleJockey::SLOT5_BUTTON_PARAM));
		addParam(createParamCentered<CKSS>(Vec(1115.f, 314.f), module, SampleJockey::SLOT6_BUTTON_PARAM));
		addParam(createParamCentered<CKSS>(Vec(1035.f, 346.f), module, SampleJockey::SLOT7_BUTTON_PARAM));
		addParam(createParamCentered<CKSS>(Vec(1115.f, 346.f), module, SampleJockey::SLOT8_BUTTON_PARAM));
		addParam(createParamCentered<CKSS>(Vec(1035.f, 378.f), module, SampleJockey::SLOT9_BUTTON_PARAM));
		addParam(createParamCentered<CKSS>(Vec(1115.f, 378.f), module, SampleJockey::SLOT10_BUTTON_PARAM));
		addParam(createParamCentered<CKSS>(Vec(1035.f, 410.f), module, SampleJockey::SLOT11_BUTTON_PARAM));
		addParam(createParamCentered<CKSS>(Vec(1115.f, 410.f), module, SampleJockey::SLOT12_BUTTON_PARAM));
		addParam(createParamCentered<CKSS>(Vec(1035.f, 442.f), module, SampleJockey::SLOT13_BUTTON_PARAM));
		addParam(createParamCentered<CKSS>(Vec(1115.f, 442.f), module, SampleJockey::SLOT14_BUTTON_PARAM));
		addParam(createParamCentered<CKSS>(Vec(1035.f, 474.f), module, SampleJockey::SLOT15_BUTTON_PARAM));
		addParam(createParamCentered<CKSS>(Vec(1115.f, 474.f), module, SampleJockey::SLOT16_BUTTON_PARAM));

		// Per-slot jacks (all visible for patching; grouped by slot). Legacy per-slot Level/Pan widgets removed.
		for (int s = 0; s < SampleJockey::SLOTS; s++) {
			float x = 40.f + s * 40.f;
			addInput(createInputCentered<PJ301MPort>(Vec(x, 74.f), module, SampleJockey::slotInputId(s, SampleJockey::SLOT_TRIGGER_IN)));
			addInput(createInputCentered<PJ301MPort>(Vec(x, 100.f), module, SampleJockey::slotInputId(s, SampleJockey::SLOT_AUDIO_IN)));
			addInput(createInputCentered<PJ301MPort>(Vec(x, 126.f), module, SampleJockey::slotInputId(s, SampleJockey::SLOT_CV1_IN)));
			addInput(createInputCentered<PJ301MPort>(Vec(x, 152.f), module, SampleJockey::slotInputId(s, SampleJockey::SLOT_CV2_IN)));
			addInput(createInputCentered<PJ301MPort>(Vec(x, 178.f), module, SampleJockey::slotInputId(s, SampleJockey::SLOT_CV3_IN)));
			addInput(createInputCentered<PJ301MPort>(Vec(x, 204.f), module, SampleJockey::slotInputId(s, SampleJockey::SLOT_PITCH_CV_IN)));
		}

		// Slice CV inputs (all visible)
		addInput(createInputCentered<PJ301MPort>(Vec(1215.f, 250.f), module, SampleJockey::SLOT1_SLICE_CV_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(1275.f, 250.f), module, SampleJockey::SLOT2_SLICE_CV_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(1215.f, 282.f), module, SampleJockey::SLOT3_SLICE_CV_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(1275.f, 282.f), module, SampleJockey::SLOT4_SLICE_CV_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(1215.f, 314.f), module, SampleJockey::SLOT5_SLICE_CV_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(1275.f, 314.f), module, SampleJockey::SLOT6_SLICE_CV_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(1215.f, 346.f), module, SampleJockey::SLOT7_SLICE_CV_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(1275.f, 346.f), module, SampleJockey::SLOT8_SLICE_CV_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(1215.f, 378.f), module, SampleJockey::SLOT9_SLICE_CV_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(1275.f, 378.f), module, SampleJockey::SLOT10_SLICE_CV_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(1215.f, 410.f), module, SampleJockey::SLOT11_SLICE_CV_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(1275.f, 410.f), module, SampleJockey::SLOT12_SLICE_CV_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(1215.f, 442.f), module, SampleJockey::SLOT13_SLICE_CV_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(1275.f, 442.f), module, SampleJockey::SLOT14_SLICE_CV_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(1215.f, 474.f), module, SampleJockey::SLOT15_SLICE_CV_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(1275.f, 474.f), module, SampleJockey::SLOT16_SLICE_CV_INPUT));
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

		void onSelectKey(const SelectKeyEvent& e) override {
		if (warriorIsModuleMenuKey(e.key, e.mods, e.action)) {
			DEBUG("SJDEBUG fallback onSelectKey module menu");
			createContextMenu();
			e.consume(this);
			return;
		}
		ModuleWidget::onSelectKey(e);
	}
	void onHoverKey(const HoverKeyEvent& e) override {
		if (warriorIsModuleMenuKey(e.key, e.mods, e.action)) {
			DEBUG("SJDEBUG fallback onHoverKey module menu");
			createContextMenu();
			e.consume(this);
			return;
		}
		ModuleWidget::onHoverKey(e);
	}

void appendContextMenu(Menu* menu) override {
		SampleJockey* m = dynamic_cast<SampleJockey*>(module);
		if (!m)
			return;

		menu->addChild(new MenuSeparator);

		menu->addChild(createSubmenuItem("Assign Selected Slot to Crossfader", "", [=](Menu* sub) {
			int sel = math::clamp((int) std::round(m->params[SampleJockey::SLOT_SELECT_PARAM].getValue()), 0, SampleJockey::SLOTS - 1) + 1;
			sub->addChild(createMenuItem(string::f("Set Slot %02d as Crossfader A", sel), "", [=]() {
				withHistory(m, [=]() { m->params[SampleJockey::XF_SLOT_A_PARAM].setValue((float)sel); });
			}));
			sub->addChild(createMenuItem(string::f("Set Slot %02d as Crossfader B", sel), "", [=]() {
				withHistory(m, [=]() { m->params[SampleJockey::XF_SLOT_B_PARAM].setValue((float)sel); });
			}));
			sub->addChild(createMenuItem("Clear Crossfader A", "", [=]() {
				withHistory(m, [=]() { m->params[SampleJockey::XF_SLOT_A_PARAM].setValue(0.f); });
			}));
			sub->addChild(createMenuItem("Clear Crossfader B", "", [=]() {
				withHistory(m, [=]() { m->params[SampleJockey::XF_SLOT_B_PARAM].setValue(0.f); });
			}));
		}));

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
					sub->addChild(createMenuItem(string::f("Slot %02d: Paste file path from clipboard", slot + 1), "", [=]() {
						std::string path = getClipboardFilePath();
						if (!path.empty())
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
		checklist("Group Crossfader Curve", [=]() { return m->curve; }, [=](int v) {
			m->curve = v;
		}, {"Linear", "Logarithmic", "Cut"});
		checklist("Pan Law", [=]() { return m->panLaw; }, [=](int v) {
			m->panLaw = v;
		}, {"Linear", "-3 dB", "-6 dB"});
		checklist("Poly Routing", [=]() { return m->polyRouting; }, [=](int v) {
			m->polyRouting = v;
		}, {"Distribute", "Broadcast"});
		checklist("Group Toggle Mode", [=]() { return m->groupToggleMode; }, [=](int v) {
			m->groupToggleMode = v;
		}, {"Exclusive", "Independent"});
		checklist("Loop Sync Pitch", [=]() { return m->loopSyncPitchMode; }, [=](int v) {
			m->loopSyncPitchMode = v;
		}, {"Tempo Rate Only", "Transpose at Sync"});
		menu->addChild(createSubmenuItem("Trigger Groups", "", [=](Menu* sub) {
			for (int g = 0; g < 8; g++) {
				sub->addChild(createSubmenuItem(string::f("Trigger Group %d", g + 1), "", [=](Menu* sub2) {
					for (int s = 0; s < 16; s++) {
						sub2->addChild(createCheckMenuItem(string::f("Slot %d", s + 1), "", [=]() {
							return (m->groupMask[s] >> g) & 1;
						}, [=]() {
							withHistory(m, [=]() {
								m->groupMask[s] ^= (1 << g);
							});
						}));
					}
				}));
			}
		}));
		menu->addChild(createSubmenuItem("MIDI input device", m->midiInput.getDeviceName(m->midiInput.deviceId), [=](Menu* sub) {
			appendMidiMenu(sub, &m->midiInput);
		}));
		menu->addChild(createSubmenuItem("MIDI input channel", m->midiInChannel == 0 ? "Omni" : string::f("%d", m->midiInChannel), [=](Menu* sub) {
			sub->addChild(createMenuItem("Omni (any channel)", m->midiInChannel == 0 ? "On" : "", [=]() { m->midiInChannel = 0; }));
			for (int c = 1; c <= 16; c++)
				sub->addChild(createMenuItem(string::f("Channel %d", c), m->midiInChannel == c ? "On" : "", [=]() { m->midiInChannel = c; }));
		}));

		menu->addChild(createMenuItem("Reset module to defaults", "", [=]() {
			withHistory(m, [=]() { m->resetAllDefaults(); });
		}));
	}
};

Model* modelSampleJockey = createModel<SampleJockey, SampleJockeyWidget>("SampleJockey");
