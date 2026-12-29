#ifndef _SID_H
#define _SID_H

#include "sound.h"
#include "SaveState.h"

#define SOUND_FREQ_PAL_C64 985248

// SID_READ_AHEAD: register accesses bring the chip to their exact machine
// cycle and sample rendering never runs past it, which keeps the timing of
// gate and ADSR changes cycle exact. It costs some speed, so it is off by
// default for the Emscripten build. Define it to 0 or 1 to override.
#ifndef SID_READ_AHEAD
#ifdef __EMSCRIPTEN__
#define SID_READ_AHEAD 0
#else
#define SID_READ_AHEAD 1
#endif
#endif

enum {
	SID6581 = 0,
	SID8580,
	SID8580DB,
	SID6581R1
};

// SID class
class SIDsound : public SoundSource, public SaveState
{
public:
	SIDsound(unsigned int model, unsigned int chnlDisableMask);
	virtual ~SIDsound();
	virtual void reset();
	//
	virtual void setReplayFreq() {
		calcEnvelopeTable();
	};
	virtual void setFrequency(unsigned int sid_frequency);
	virtual void setSampleRate(unsigned int sampleRate_);
	virtual void calcSamples(short *buf, unsigned int count);
	virtual void skipSamples(unsigned int count);
#if SID_READ_AHEAD
	virtual void calcSamplesAhead(short *buf, unsigned int count);
	virtual void setRenderLimit(ClockCycle cycle, unsigned int frq);
	virtual void holdSamples() {
		// the chip keeps running with the machine; only the samples of the
		// cycles already advanced are dropped
		cyclesAhead = 0;
	}
#endif
	virtual const char *getChunkId(unsigned int n) { return n ? NULL : "SID "; }
	virtual void syncState(unsigned int n, StateStream &s);
	virtual void readState();
	//
	inline void updateState(unsigned int cyclesToDo);
	inline int getOutput(int cyclesToDo);
#if SID_READ_AHEAD
	void catchUpOnState(ClockCycle currCycle);
#else
	void catchUpOnState(ClockCycle) {}
#endif
	inline void advanceForSample(unsigned int cycles);
	static void setModel(unsigned int model);
	void calcEnvelopeTable();
	unsigned char read(unsigned int adr);
	void write(unsigned int adr, unsigned char byte);
	void enableDisableChannel(unsigned int ch, bool enabled) {
		voice[ch].disabled = !enabled;
	}
	static void flipSidModel(void *n) {
		model_ = (model_ + 1) % 4;
		setModel(model_);
	}
	static bool applySidModel() {
		if (model_ > 3)
			return false;
		setModel(model_);
		return true;
	}
	static const char *getSidModelLabel() {
		const char *label[] = { "6581R4", "8580", "8580+DB", "6581R1" };
		return label[model_];
	}
	static rvar_t sidSettings[2];
	void setPaddleReadCallback(CallBackReadMemory func);

private:

	// SIDsound waveforms
	enum {
		WAVE_NONE, WAVE_TRI, WAVE_SAW, WAVE_TRISAW, WAVE_PULSE,
		WAVE_TRIPULSE, WAVE_SAWPULSE, WAVE_TRISAWPULSE,	WAVE_NOISE
	};
	// Envelope Genarator states
	enum {
		EG_ATTACK, EG_DECAY, EG_RELEASE
	};
	// Filter types
	enum {
		FILTER_NONE, FILTER_LP, FILTER_BP, FILTER_LPBP, FILTER_HP, FILTER_NOTCH, FILTER_HPBP, FILTER_ALL
	};
	// Class for SID voices
	class SIDVoice {
	public:
		unsigned int index;		// index of voice
		int wave;				// the selected waveform
		int egState;			// state of the EG
		SIDVoice *modulatedBy;	// the voice that modulates this one
		SIDVoice *modulatesThis;// the voice that is modulated by this one

		unsigned int accu;		// accumulator of the waveform generator, 8.16 fixed
		unsigned int accPrev;	// previous accu value (for ring modulation)
		unsigned int shiftReg;	// shift register for noise waveform
		unsigned int waveNoiseOut; // stored value of noise output
		bool msbAccuRisingEdge;
		int lastWaveFormOutput;

		unsigned int freq;	// voice frequency
		unsigned int pw;		// pulse-width value

		unsigned int envAttack;		// attack rate index
		unsigned int envDecay;		// decay rate index
		unsigned int envSustainLevel;
		unsigned int envRelease;	// release rate index
		unsigned int envRate;		// rate index currently compared against
		unsigned int envCurrLevel;	// envelope counter
		unsigned int envRead;		// value visible through the ENV3 register
		unsigned int envCounter;	// 15 bit LFSR rate counter
		unsigned int envResetLfsr;
		unsigned int envExpCounter;
		unsigned int envExpPeriod;
		unsigned int envCounterEnabled;
		unsigned int envNextState;
		unsigned int envStatePipeline;
		unsigned int envEnvelopePipeline;
		unsigned int envExponentialPipeline;

		unsigned int gate;		// EG gate flag
		unsigned int ring;		// ring modulation flag
		unsigned int test;		// test flag
		unsigned int filter;	// voice filtered flag
		unsigned int muted;		// voice muted flag (only for 3rd voice)
		bool		disabled;	// voice disabled

		// This bit is set for the modulating voice,
		// not for the modulated one (compared to the real one)
		unsigned int sync; // sync modulation flag

		inline void doAccuCycles(const unsigned int count);
		inline void updateShiftReg();
		inline void doEnvelopeGenerator(const unsigned int cycles);
		inline void envStateChange();
		inline void envSetExpPeriod();
		void envGate(bool on);
		inline void applySync();

	} voice[3];			// array for the 3 channels
	int volume;			// SID Master volume
	unsigned int sidBaseFreq;	// SID base frequency
	unsigned int sidCyclesPerSampleInt;
	unsigned int clockDeltaRemainder; // Accumulator for frequency conversion
	unsigned int clockDeltaFraction; // Fractional component for frequency conversion
	ClockCycle stateTime; // machine cycle the chip state has been advanced to
	bool stateTimeValid; // stateTime refers to the current machine clock
	ClockCycle renderLimit; // machine cycle rendering may advance the state to
	int cyclesAhead; // cycles the state is ahead of the rendered samples (negative: behind)
	static int dcMixer; // different for 6581 and 8580 (constant level output for digi)
	static int dcVoice;
	static int dcWave;
	int dcDigiBlaster;
	int extIn;
	//
	unsigned int clock();
	// Wave generator functions
	inline static int waveTriangle(SIDVoice &v);
	inline static int waveSaw(SIDVoice &v);
	inline static int wavePulse(SIDVoice &v);
	inline static int waveTriSaw(SIDVoice &v);
	inline static int waveTriPulse(SIDVoice &v);
	inline static int waveSawPulse(SIDVoice &v);
	inline static int waveTriSawPulse(SIDVoice &v);
	inline static int waveNoise(unsigned int shiftReg);
	inline static int getWaveSample(SIDVoice &v);
	
	static const unsigned int RateCountPeriod[16]; // Factors for A/D/S/R Timing
	static unsigned int masterVolume;
	unsigned char reg[32];
	// filter stuff
	unsigned char	filterType; // filter type
	static unsigned int	filterCutoff;	// SID filter frequency
	unsigned char	filterResonance;	// filter resonance (0..15)
	static int cutOffFreq[2048];	// filter cutoff frequency register
	int resonanceCoeffDiv1024;		// filter resonance * 1024
	static int w0;					// filter cutoff freq
	void setResonance();
	static void setFilterCutoff();
	int filterOutput(unsigned int cycles, int Vi);
	int Vhp; // highpass
	int Vbp; // bandpass
	int Vlp; // lowpass
	//
	unsigned char lastByteWritten;// Last value written to the SID
	static unsigned int model_;
	static unsigned int combinedWaveFormMask;
	bool enableDigiBlaster;
	// Paddle
	CallBackReadMemory readPaddle_;
	static unsigned char readPaddleEmpty(unsigned short) {
		return 0xFF;
	}
};

/*
	Wave outputs
*/
inline int SIDsound::waveTriangle(SIDVoice &v)
{
	unsigned int msb = (v.ring ? v.accu ^ v.modulatedBy->accu : v.accu)
		& 0x800000;
	// triangle wave 15 bit only
	return ((msb ? ~v.accu : v.accu) >> 11) & 0xFFF;
}

inline int SIDsound::waveSaw(SIDVoice &v)
{
	return v.accu >> 12;
}

inline int SIDsound::wavePulse(SIDVoice &v)
{
	// square wave starts high
	return (v.test | (v.accu >= v.pw ? 0xFFF : 0x000));
}

inline int SIDsound::waveTriSaw(SIDVoice &v)
{
	unsigned int sm = (waveTriangle(v)) & (waveSaw(v));
	return (sm>>1) & (sm<<1);
}

inline int SIDsound::waveTriPulse(SIDVoice &v)
{
	unsigned int sm = (waveTriangle(v)) & (wavePulse(v));
	return (sm>>1) & (sm<<1);
}

inline int SIDsound::waveSawPulse(SIDVoice &v)
{
	unsigned int sm = (waveSaw(v)) & (wavePulse(v));
	return (sm >> 1) & (sm << 1);
}

inline int SIDsound::waveTriSawPulse(SIDVoice &v)
{
	unsigned int sm = (waveTriangle(v)) & (waveSaw(v)) & (wavePulse(v));
	return (sm>>1) & (sm<<1);
}

#endif
