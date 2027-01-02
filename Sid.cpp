//  Issues:
//  - Filter cutoff frequencies not 100% accurate
//  - Combined waveforms of the 6581 incorrect (SID card used 8580 anyway)
//  - filter distortion not emulated
//  - no joystick or paddle support
//  - probably many more

#include <math.h>
#include "Sid.h"

#define DIGIBLASTER_MULT 14
#define EXACT_SYNC 1

#ifndef M_PI
#define M_PI 3.1415926535897932384626433832795
#endif

// Hack to store master volume
unsigned int SIDsound::masterVolume = 0;
// ugly but necessary for SID model selection to work for now
unsigned int SIDsound::model_ = SID6581;
unsigned int SIDsound::combinedWaveFormMask;
int SIDsound::dcMixer;
int SIDsound::dcVoice;
int SIDsound::dcWave;
int SIDsound::w0;
int SIDsound::cutOffFreq[2048];
unsigned int SIDsound::filterCutoff;
rvar_t SIDsound::sidSettings[2] = {
	{ "SID model", "SidModel", SIDsound::flipSidModel, &SIDsound::model_, RVAR_STRING_FLIPLIST, SIDsound::getSidModelLabel, SIDsound::applySidModel, RVAR_NOT_SAVED },
	{ "", "", NULL, NULL, RVAR_NULL, NULL }
};

//
//	Random number generator for noise waveform
//

// Test a bit. Returns 1 if bit is set.
inline static long bit(long val, unsigned int bitnr)
{
	return (val >> bitnr) & 1;
}

inline void SIDsound::SIDVoice::updateShiftReg()
{
	unsigned int bit22 = bit(shiftReg,22);
	unsigned int bit17 = bit(shiftReg,17);

	// Shift 1 bit left
	shiftReg = ((shiftReg) << 1);// & 0x7fffff;

	// Feed bit 0
	shiftReg = shiftReg | (bit22 ^ bit17);
	// Store output
	waveNoiseOut = waveNoise(shiftReg);
}

inline int SIDsound::waveNoise(unsigned int shiftReg)
{
	// Pick out bits to make output value, left shift by 4
	return
		(bit(shiftReg,22) << 11) |
		(bit(shiftReg,20) << 10) |
		(bit(shiftReg,16) << 9) |
		(bit(shiftReg,13) << 8) |
		(bit(shiftReg,11) << 7) |
		(bit(shiftReg, 7) << 6) |
		(bit(shiftReg, 4) << 5) |
		(bit(shiftReg, 2) << 4);
};

void SIDsound::setModel(unsigned int model)
{
	int i;
	double *temp = NULL;

	temp = new double[2048];
	if (!temp)
		return;

	switch (model) {
		case SID8580DB:
		case SID8580:
			for ( i=0; i<2048; i++) {
				temp[i] = 12500.0 * (i + 1) / 2048.0; // specs and YAPE
			}
			dcWave = 0x000;
			dcMixer = 0;
			dcVoice = 0;
			combinedWaveFormMask = 0xFF;
			break;

		case SID6581: // R4 actually
			for (i = 0; i < 2048; i++)
				temp[i] = 240.0 + 11060.0 * (1.0 + tanh(((double)i - 1214.0) / 323.0)) / 2.0;
			dcWave = 0x380;
			dcMixer = -0xFFF*0xFF/18 >> 7;
			dcVoice = 0x800*0xFF;
			combinedWaveFormMask = 0x3F;
			break;

		case SID6581R1: // 6581 R1
			// exponential rise up to FC = 0x3FF, then a step down at FC = 0x400 and a saturating rise
			for (i = 0; i < 1024; i++)
				temp[i] = 198.6 + 11.29 * exp((double)i / 162.4);
			for (; i < 2048; i++) {
				double x = ((double)i - 1024.0) / 1023.0;
				temp[i] = 4600.0 + 13400.0 * x * (2.0 - x);
			}
			dcWave = 0x380;
			dcMixer = -0xFFF*0xFF/18 >> 7;
			dcVoice = 0x800*0xFF;
			combinedWaveFormMask = 0x3F;
			break;
	}
	for (i=0; i<2048; i++) {
		const double freqDomainDivCoeff = 2 * M_PI * 1.048576;
		// The filter works on the sampled and held voice mix which loses some high frequencies,
		// the factor compensates for that
		static constexpr double sampleHoldCompensation = 1.15;
		cutOffFreq[i] = int(temp[i] * sampleHoldCompensation * freqDomainDivCoeff);
	}
	delete [] temp;
	setFilterCutoff();
	model_ = model;
}

void SIDsound::setPaddleReadCallback(CallBackReadMemory func)
{
	readPaddle_ = func ? func : readPaddleEmpty;
}

// Static data members
// Position of each rate counter value in the counter's 32767 long sequence
// starting from 0x7fff, and the value at each position, so that runs of idle
// cycles can be skipped in one step.
static const unsigned int lfsrLength = 0x7FFF;
static unsigned short lfsrPosition[0x8000];
static unsigned short lfsrValue[0x7FFF];

static void buildLfsrTables()
{
	if (lfsrValue[0])
		return;
	unsigned int counter = 0x7FFF;
	for (unsigned int i = 0; i < lfsrLength; i++) {
		lfsrValue[i] = (unsigned short) counter;
		lfsrPosition[counter] = (unsigned short) i;
		const unsigned int feedback = ((counter >> 14) ^ (counter >> 13)) & 1;
		counter = ((counter << 1) | feedback) & 0x7FFF;
	}
}

const unsigned int SIDsound::RateCountPeriod[16] = {
	0x7F00,0x0006,0x003C,0x0330,0x20C0,0x6755,0x3800,0x500E,
	0x1212,0x0222,0x1848,0x59B8,0x3840,0x77E2,0x7625,0x0A93
};

void SIDsound::calcEnvelopeTable()
{
	// number of SID clocks per sample
	sidCyclesPerSampleInt = (unsigned int) ((double) sidBaseFreq / (double) sampleRate);
	clockDeltaFraction = sidBaseFreq - sidCyclesPerSampleInt * sampleRate;
	clockDeltaRemainder = 0;
}

void SIDsound::setFrequency(unsigned int sid_frequency = SOUND_FREQ_PAL_C64)
{
	if (sid_frequency) {
		sidBaseFreq = sid_frequency;
	}
	calcEnvelopeTable();
}

void SIDsound::setSampleRate(unsigned int sampleRate_)
{
	sampleRate = sampleRate_;
	calcEnvelopeTable();
}

SIDsound::SIDsound(unsigned int model, unsigned int chnlDisableMask) : stateTime(0), stateTimeValid(false), renderLimit(0), cyclesAhead(0), enableDigiBlaster(false)
{
	unsigned int i;

	setId("SID0");
	// Link voices together
	for (i=0; i<3; i++) {
		voice[i].index = i;
		voice[i].modulatedBy = &voice[(i+2)%3]; // previous voice
		voice[i].modulatesThis = &voice[(i+1)%3]; // next voice
		voice[i].disabled = !!((chnlDisableMask >> i) & 1);
	}
	buildLfsrTables();
	// startup defaults
	sidBaseFreq = SOUND_FREQ_PAL_C64;
	sampleRate = SAMPLE_FREQ;
	filterCutoff = 0;
	setModel(model);
	calcEnvelopeTable();
	reset();
	setPaddleReadCallback(readPaddleEmpty);
}

void SIDsound::reset(void)
{
	volume = masterVolume;

	lastByteWritten = 0;

	for (int v=0; v<3; v++) {
		voice[v].wave = WAVE_NONE;
		voice[v].egState = EG_RELEASE;
		voice[v].envNextState = EG_RELEASE;
		voice[v].accu = 0;
		voice[v].freq = voice[v].pw = 0;
		voice[v].envCurrLevel = voice[v].envRead = voice[v].envSustainLevel = 0;
		voice[v].gate = voice[v].ring = voice[v].test = 0;
		voice[v].filter = voice[v].sync = false;
		voice[v].muted = 0;
		// Initial value of internal shift register
		voice[v].shiftReg = 0x7FFFFC;
		voice[v].envExpCounter = 0;
		// don't forget to zero the cached wave noise
		voice[v].waveNoiseOut = 0;
		voice[v].envAttack = voice[v].envDecay = voice[v].envRelease = voice[v].envRate = 0;
		voice[v].envExpPeriod = 1;
		voice[v].envCounterEnabled = 0;
		voice[v].envStatePipeline = voice[v].envEnvelopePipeline = voice[v].envExponentialPipeline = 0;
		voice[v].envCounter = 0x7fff;
		voice[v].envResetLfsr = 0;
		voice[v].lastWaveFormOutput = 0;
	}
	for (unsigned int i = 0; i < 32; i++)
		reg[i] = 0;

	filterType = FILTER_NONE;
	filterCutoff = filterResonance = 0;

	Vhp = Vbp = Vlp = 0;
	setFilterCutoff();
	setResonance();

	dcDigiBlaster = 0;
	clockDeltaRemainder = 0;
	stateTime = 0;
	stateTimeValid = false;
	renderLimit = 0;
	cyclesAhead = 0;
}

void SIDsound::syncState(unsigned int n, StateStream &s)
{
	unsigned char lastByte = lastByteWritten;
	unsigned int i;

	s.bytes(reg, sizeof(reg));
	if (s.isLoading()) {
		// everything that follows from the registers
		for (i = 0; i < 32; i++)
			write(i, reg[i]);
	}
	s.u8(lastByte);
	lastByteWritten = lastByte;
	for (i = 0; i < 3; i++) {
		SIDVoice &v = voice[i];
		s.u32(v.accu);
		s.u32(v.accPrev);
		s.u32(v.shiftReg);
		s.u32(v.waveNoiseOut);
		s.flag(v.msbAccuRisingEdge);
		s.u32(v.lastWaveFormOutput);
		s.u8(v.egState, EG_RELEASE, EG_RELEASE);
		s.u8(v.envNextState, EG_RELEASE, EG_RELEASE);
		s.u8(v.envRate, 15);
		s.u8(v.envCurrLevel);
		s.u8(v.envRead);
		s.u16(v.envCounter, 0x7FFF, 0x7FFF);
		s.u32(v.envResetLfsr);
		s.u32(v.envExpCounter);
		s.u8(v.envExpPeriod);
		if (!v.envExpPeriod)
			v.envExpPeriod = 1;
		s.u8(v.envCounterEnabled);
		s.u32(v.envStatePipeline);
		s.u32(v.envEnvelopePipeline);
		s.u32(v.envExponentialPipeline);
	}
	s.u32(Vhp);
	s.u32(Vbp);
	s.u32(Vlp);
	// how far the chip is, on the clock of the machine
	s.u32(clockDeltaRemainder);
	s.u64(stateTime);
	s.flag(stateTimeValid);
	s.u64(renderLimit);
	s.u32(cyclesAhead);
	if (s.isLoading()) {
		setFilterCutoff();
		setResonance();
	}
}

void SIDsound::readState()
{
	readVar(&reg, sizeof(reg) / sizeof(reg[0]));
	//
	for (unsigned int i = 0; i < 32; i++) {
		write(i, reg[i]);
	}
	for (unsigned int i = 0; i < 3; i++) {
		SIDVoice &v = voice[i];
		readVar(&v.accu, sizeof(v.accu));
		readVar(&v.accPrev, sizeof(v.accPrev));
		readVar(&v.egState, sizeof(v.egState));
		readVar(&v.envCounter, sizeof(v.envCounter));
		readVar(&v.envExpCounter, sizeof(v.envExpCounter));
		readVar(&v.shiftReg, sizeof(v.shiftReg));
	}
	//readVar(&clockDeltaRemainder, sizeof(clockDeltaRemainder));
	setFilterCutoff();
}

inline int SIDsound::getWaveSample(SIDVoice &v)
{
	switch (v.wave) {
		case WAVE_TRI:
			return waveTriangle(v);
		case WAVE_SAW:
			return waveSaw(v);
		case WAVE_PULSE:
			return wavePulse(v);
		case WAVE_TRISAW:
			return waveTriSaw(v);
		case WAVE_TRIPULSE:
			return waveTriPulse(v);
		case WAVE_SAWPULSE:
			return waveSawPulse(v);
		case WAVE_TRISAWPULSE:
			return waveTriSawPulse(v);
		case WAVE_NOISE:
			return v.waveNoiseOut;
		case WAVE_NONE:
			return v.lastWaveFormOutput;
		default:
			return 0x000;
	}
}

unsigned char SIDsound::read(unsigned int adr)
{
	switch (adr) {
	case 0x19:
	case 0x1A:
		// POTX/POTY paddle potentiometers
		lastByteWritten = 0;
		return readPaddle_(adr - 0x19);

		// Voice 3 (only) oscillator readout
		// 8 most significant bits
		case 0x1B:
			lastByteWritten = 0;
			{
				unsigned int bits = (voice[2].wave >> 4) & 0xF;
				// check if power of 2, i.e. no combined waveform
				unsigned char mask = !(bits & (bits - 1)) ? 0xFF : combinedWaveFormMask;
				return (unsigned char)(voice[2].lastWaveFormOutput >> 4) & (mask);
			}

		// Voice 3 EG readout
		case 0x1C:
			return (unsigned char)voice[2].envRead;

		case 0x1E: // Digiblaster DAC readout
			if (enableDigiBlaster && model_ == SID8580)
			{
				return (unsigned char) (dcDigiBlaster >> DIGIBLASTER_MULT);
			}
			return lastByteWritten;

		default:
			// Write-only registers return the last value written
			return lastByteWritten;
	}
}

void SIDsound::write(unsigned int adr, unsigned char value)
{
	lastByteWritten = value;

	SIDVoice &v = voice[adr/7];
	switch (adr) {
		case 0:
		case 7:
		case 14:
			v.freq = (unsigned short)((v.freq & 0xff00) | value);
			break;

		case 1:
		case 8:
		case 15:
			v.freq = (unsigned short)((v.freq & 0xff) | (value << 8));
			break;

		case 2:
		case 9:
		case 16:
			v.pw = (v.pw & 0xf00000) | (value << 12);
			break;

		case 3:
		case 10:
		case 17:
			v.pw = (v.pw & 0x0ff000) | ((value & 0xf) << 20);
			break;

		case 4:
		case 11:
		case 18:
			if ((value ^ v.gate) & 1) {
				v.gate = value & 1;
				v.envGate(v.gate != 0);
			}
			v.sync = value & 2;
			v.ring = value & 4;
			if ((value & 8) && !v.test) {
				v.accu = 0;
				v.shiftReg = 0x7fffff;
				v.test = 0xFFF;
			} else if (v.test && !(value & 8)) {
				v.test = 0x000;
			}
			v.wave = (value >> 4) & 0x0F;
			if (v.wave > 8) {
				v.shiftReg &= 0x7fffff^(1<<22)^(1<<20)^(1<<16)^(1<<13)^(1<<11)^(1<<7)^(1<<4)^(1<<2);
				v.waveNoiseOut = 0;
			} else if (!v.wave) {
				// Latch wave output if waveform 0 is selected
				// Waveform 0 outputs the previous oscillator value (with analogue fade in the real chip)
				// Note: we would not need this if SID emulation was cycle based
				v.lastWaveFormOutput = getWaveSample(v);
			}
			break;

		case 5:
		case 12:
		case 19:
			v.envAttack = value >> 4;
			v.envDecay = value & 0x0F;
			if (v.egState == EG_ATTACK)
				v.envRate = v.envAttack;
			else if (v.egState == EG_DECAY)
				v.envRate = v.envDecay;
			break;

		case 6:
		case 13:
		case 20:
			v.envSustainLevel = (value >> 4) * 0x11;
			v.envRelease = value & 0x0F;
			if (v.egState == EG_RELEASE)
				v.envRate = v.envRelease;
			break;

		case 21:
			if ((value ^ filterCutoff) & 7) {
				filterCutoff = (value & 7) | (filterCutoff & 0x7F8);
				setFilterCutoff();
			}
			break;

		case 22:
			filterCutoff = (value << 3) | (filterCutoff & 7);
			setFilterCutoff();
			break;

		case 23:
			voice[0].filter = value & 1;
			voice[1].filter = value & 2;
			voice[2].filter = value & 4;
			filterResonance = (unsigned char)(value >> 4);
			setResonance();
			break;

		case 24:
			volume = value & 0x0F;
			voice[2].muted = value & 0x80;
			filterType = (unsigned char)((value >> 4) & 7);
			break;

		case 30: // Digiblaster DAC
			if (enableDigiBlaster && model_ == SID8580)
			{
				dcDigiBlaster = (value ^ 0x00) << DIGIBLASTER_MULT;
			}
			break;

		case 31: // Digiblaster ADC
			break;
	}
	reg[adr] = value;
}

inline void SIDsound::setFilterCutoff()
{
	w0 = cutOffFreq[filterCutoff];
	// Limit cutoff to Nyquist frq to keep the sample based filter stable
	const int NyquistFrq = sampleRate / 2;
	const int maxCutOff = NyquistFrq > 16000 ? 16000 : NyquistFrq;
	const double freqDomainDivCoeff = 2 * M_PI * 1.048576;
	const int w0MaxDt = int(maxCutOff * freqDomainDivCoeff); // 16000
	if (w0 > w0MaxDt) w0 = w0MaxDt;
}

inline void SIDsound::setResonance()
{
	resonanceCoeffDiv1024 = (int)(1579.2 * exp(-0.087 * ((double)(filterResonance + 1))) + 0.5);
}

inline unsigned int SIDsound::clock()
{
	unsigned int count = sidCyclesPerSampleInt;
	unsigned int newCount = clockDeltaFraction + clockDeltaRemainder;

	if (newCount >= sampleRate) {
		clockDeltaRemainder = newCount - sampleRate;
		count++;
	} else
		clockDeltaRemainder = newCount;
	return count;
}

// simplified version of http://bel.fi/~alankila/c64-sw/index-cpp.html
inline int SIDsound::filterOutput(unsigned int cycles, int Vi)
{
	const int w0deltaTime = w0 >> 6;
	Vi >>= 7;
	unsigned int count = cycles;

	do {
		int dVlp = (w0deltaTime * Vbp >> 14);
		Vlp -= dVlp;
		int dVbp = (w0deltaTime * Vhp >> 14);
		Vbp -= dVbp;
		Vhp = (Vbp * resonanceCoeffDiv1024 >> 10) - Vlp - Vi;
	} while (--count);

	int Vf;

	switch (filterType) {
		default:
		case FILTER_NONE:
			Vf = 0;
			break;
		case FILTER_LP:
			Vf = Vlp;
			break;
		case FILTER_BP:
			Vf = Vbp;
			break;
		case FILTER_LPBP:
			Vf = Vlp + Vbp;
			break;
		case FILTER_HP:
			Vf = Vhp;
			break;
		case FILTER_NOTCH:
			Vf = Vlp + Vhp;
			break;
		case FILTER_HPBP:
			Vf = Vbp + Vhp;
			break;
		case FILTER_ALL:
			Vf = Vlp + Vbp + Vhp;
			break;
	}
	return Vf << 7;
}

inline void SIDsound::SIDVoice::envSetExpPeriod()
{
	switch (envCurrLevel) {
	case 0xff: envExpPeriod = 1; break;
	case 0x5d: envExpPeriod = 2; break;
	case 0x36: envExpPeriod = 4; break;
	case 0x1a: envExpPeriod = 8; break;
	case 0x0e: envExpPeriod = 16; break;
	case 0x06: envExpPeriod = 30; break;
	case 0x00: envExpPeriod = 1; break;
	}
}

inline void SIDsound::SIDVoice::envStateChange()
{
	--envStatePipeline;
	switch (envNextState) {
	case EG_ATTACK:
		if (!envStatePipeline) {
			egState = EG_ATTACK;
			envRate = envAttack;
			envCounterEnabled = 1;
		}
		break;
	case EG_RELEASE:
		if ((egState == EG_ATTACK && !envStatePipeline) || (egState == EG_DECAY && envStatePipeline == 1)) {
			egState = EG_RELEASE;
			envRate = envRelease;
		}
		break;
	}
}

void SIDsound::SIDVoice::envGate(bool on)
{
	if (on) {
		// The decay rate stays in effect until the attack state is entered.
		// Entering it is held back while an exponential step that is already
		// under way (or about to start) still has to pass through the pipeline.
		envNextState = EG_ATTACK;
		egState = EG_DECAY;
		envRate = envDecay;
		if (envExponentialPipeline)
			envStatePipeline = 3;
		else if (envResetLfsr && envCounterEnabled && envExpCounter + 1 == envExpPeriod)
			envStatePipeline = envExpPeriod != 1 ? 4 : 3;
		else
			envStatePipeline = 2;
	} else {
		envNextState = EG_RELEASE;
		envStatePipeline = envEnvelopePipeline ? 3 : 2;
	}
}

// Envelope generator. The rate counter is a 15 bit LFSR that is compared with
// the value belonging to the current rate; a match restarts the counter and
// clocks the exponential divider and the envelope counter through a small
// pipeline. Based on:
// http://blog.kevtris.org/?p=13
inline void SIDsound::SIDVoice::doEnvelopeGenerator(const unsigned int cycles)
{
	unsigned int count = cycles;

	do {
		// Nothing is pending, so until the rate counter reaches the compare
		// value each cycle only shifts it: jump over those cycles at once.
		if (!(envStatePipeline | envEnvelopePipeline | envExponentialPipeline | envResetLfsr)) {
			envRead = envCurrLevel;
			const unsigned int pos = lfsrPosition[envCounter];
			const unsigned int target = lfsrPosition[RateCountPeriod[envRate & 0x0f]];
			const unsigned int distance = target >= pos ? target - pos : target + lfsrLength - pos;
			if (count <= distance) {
				const unsigned int next = pos + count;
				envCounter = lfsrValue[next >= lfsrLength ? next - lfsrLength : next];
				return;
			}
			envCounter = RateCountPeriod[envRate & 0x0f];
			count -= distance;
		}

		envRead = envCurrLevel;

		if (envStatePipeline)
			envStateChange();

		if (envEnvelopePipeline && --envEnvelopePipeline == 0) {
			if (envCounterEnabled) {
				if (egState == EG_ATTACK) {
					envCurrLevel = (envCurrLevel + 1) & 0xFF;
					if (envCurrLevel == 0xff) {
						egState = EG_DECAY;
						envRate = envDecay;
					} else if (envCurrLevel == 0) {
						// wrapped from 0xff: frozen at zero until the next attack
						envCounterEnabled = 0;
					}
				} else {
					envCurrLevel = (envCurrLevel - 1) & 0xFF;
					if (envCurrLevel == 0)
						envCounterEnabled = 0;
				}
				envSetExpPeriod();
			}
		} else if (envExponentialPipeline && --envExponentialPipeline == 0) {
			envExpCounter = 0;
			if ((egState == EG_DECAY && envCurrLevel != envSustainLevel) || egState == EG_RELEASE)
				envEnvelopePipeline = 1;
		} else if (envResetLfsr) {
			envCounter = 0x7fff;
			envResetLfsr = 0;
			if (egState == EG_ATTACK) {
				envExpCounter = 0;
				envEnvelopePipeline = 2;
			} else if (envCounterEnabled && ++envExpCounter == envExpPeriod) {
				envExponentialPipeline = envExpPeriod != 1 ? 2 : 1;
			}
		}

		if (envCounter != RateCountPeriod[envRate & 0x0f]) {
			const unsigned int feedback = ((envCounter >> 14) ^ (envCounter >> 13)) & 1;
			envCounter = ((envCounter << 1) | feedback) & 0x7FFF;
		} else {
			envResetLfsr = 1;
		}
	} while (--count);
}

inline void SIDsound::SIDVoice::doAccuCycles(const unsigned int cyclesToDo)
{
	if (!test && freq) {
		// Update accumulator
		const unsigned int add = freq * cyclesToDo;
		accPrev = accu;
		accu += add;

		// noise shift register is updating even when waveform is not selected
		unsigned int accNext = accPrev;
		do {
			const unsigned int accOld = accNext;
			accNext += freq;
			// Update noise shift register when bit 19 is rising high (FIXME: this is delayed by 2 cycles)
			if (!(accOld & 0x080000) && (accNext & 0x080000))
				updateShiftReg();
		} while (accNext < accu);
		// accu is 24 bit
		accu &= 0xFFFFFF;
	}
	msbAccuRisingEdge = !(accPrev & 0x800000) && (accu & 0x800000);
}

inline void SIDsound::SIDVoice::applySync()
{
#if EXACT_SYNC
	if (modulatesThis->sync && msbAccuRisingEdge && !(sync && !(modulatedBy->msbAccuRisingEdge)))
		modulatesThis->accu = 0;
#else
	if (modulatesThis->sync && msbAccuRisingEdge && !(sync && !(modulatedBy->msbAccuRisingEdge)))
		modulatesThis->accu = (accu - 0x800000) & 0xFFFFFF;
#endif
}

inline void SIDsound::updateState(unsigned int cyclesToDo)
{
	// Unrolled loop for the three voices
	// Waveform generators
	voice[0].doAccuCycles(cyclesToDo);
	voice[1].doAccuCycles(cyclesToDo);
	voice[2].doAccuCycles(cyclesToDo);
	// Apply syncing when all oscillators are updated
	voice[0].applySync();
	voice[1].applySync();
	voice[2].applySync();
	// Remember last value for OSC3 readout
	voice[2].lastWaveFormOutput = getWaveSample(voice[2]);
	// Envelope generators
	voice[0].doEnvelopeGenerator(cyclesToDo);
	voice[1].doEnvelopeGenerator(cyclesToDo);
	voice[2].doEnvelopeGenerator(cyclesToDo);
}

inline int SIDsound::getOutput(int cyclesToDo)
{
	// Outputs for normal and filtered sounds
	int sumFilteredOutput = 0;
	int sumOutput = 0;

	// Filtered and unfiltered output
	unsigned int j = 2;
	do {
		SIDVoice& v = voice[j];
		// test bit sets pulse high
		int output = v.test ? 0xFFF : getWaveSample(v);
		int envelope = v.envCurrLevel & 0xFF; // envelope is 8 bits

		if (v.filter)
			sumFilteredOutput += (output - dcWave) * envelope + dcVoice;
		else {
			if (v.muted)
				sumOutput += (0x0000 - dcWave) * envelope + dcVoice;
			else
				sumOutput += (output - dcWave) * envelope + dcVoice;
		}
	} while (j--);

	return (sumOutput + filterOutput(cyclesToDo, sumFilteredOutput)
		+ dcMixer + dcDigiBlaster) * volume;
}

#if SID_READ_AHEAD
// Steps the state for one sample, using up the cycles register accesses have
// already advanced first, and never going past the cycle the current batch of
// samples reaches. What cannot be stepped yet is owed and taken from the next
// catch-up, so register accesses always find the chip at their own cycle.
inline void SIDsound::advanceForSample(unsigned int cycles)
{
	int todo = (int) cycles;
	if (cyclesAhead > 0) {
		const int used = cyclesAhead < todo ? cyclesAhead : todo;
		cyclesAhead -= used;
		todo -= used;
	}
	if (todo > 0) {
		const ClockCycle room = renderLimit > stateTime ? renderLimit - stateTime : 0;
		const int step = room < (ClockCycle) todo ? (int) room : todo;
		if (step) {
			updateState(step);
			stateTime += step;
		}
		cyclesAhead -= todo - step;
	}
}
#else
inline void SIDsound::advanceForSample(unsigned int cycles)
{
	updateState(cycles);
}
#endif

void SIDsound::calcSamples(short *buf, unsigned int count)
{
	do {
		const int cyclesToDo = clock();
		advanceForSample(cyclesToDo);
		// the 6581 mixing offsets leave little headroom with filtered voices;
		// saturate instead of letting the conversion wrap around
		int sample = getOutput(cyclesToDo) >> 11;
		if (sample > 32767) sample = 32767;
		else if (sample < -32768) sample = -32768;
		*buf++ = (short) sample;
	} while (--count);
}

#if SID_READ_AHEAD
// Samples ahead of the machine are rendered from a copy of the state: the
// chip itself has to stay at the machine's time for register accesses.
void SIDsound::calcSamplesAhead(short *buf, unsigned int count)
{
	const SIDVoice savedVoice[3] = { voice[0], voice[1], voice[2] };
	const int savedVhp = Vhp, savedVbp = Vbp, savedVlp = Vlp;
	const unsigned int savedRemainder = clockDeltaRemainder;
	const ClockCycle savedTime = stateTime, savedLimit = renderLimit;
	const int savedAhead = cyclesAhead;

	renderLimit = ~(ClockCycle) 0;
	calcSamples(buf, count);

	for (unsigned int i = 0; i < 3; i++)
		voice[i] = savedVoice[i];
	Vhp = savedVhp;
	Vbp = savedVbp;
	Vlp = savedVlp;
	clockDeltaRemainder = savedRemainder;
	stateTime = savedTime;
	renderLimit = savedLimit;
	cyclesAhead = savedAhead;
}

void SIDsound::setRenderLimit(ClockCycle cycle, unsigned int frq)
{
	if (frq == sidBaseFreq)
		renderLimit = cycle;
	else if (frq == 2 * sidBaseFreq)
		renderLimit = cycle >> 1;
	else
		renderLimit = cycle / frq * sidBaseFreq + (cycle % frq) * sidBaseFreq / frq;
}
#endif

void SIDsound::skipSamples(unsigned int count)
{
	while (count--)
		advanceForSample(clock());
}

SIDsound::~SIDsound()
{
	masterVolume = volume;
}

#if SID_READ_AHEAD
// Brings the chip state up to the given machine cycle. Register accesses
// call this so that they observe and modify the chip at the exact cycle,
// while the sample renderer consumes the cycles advanced this way first.
void SIDsound::catchUpOnState(ClockCycle currCycle)
{
	// The machine clock is not necessarily restarted together with the chip
	// (and may be restarted without it), so the first access after a reset
	// or a clock that went backwards only establishes the time reference.
	if (!stateTimeValid || currCycle + ((ClockCycle) 1 << 21) < stateTime) {
		stateTime = currCycle;
		cyclesAhead = 0;
		stateTimeValid = true;
		return;
	}
	if (currCycle > stateTime) {
		// Long gaps without output (sound paused, warp, dropped fragments)
		// still have to pass for the chip. Beyond this many cycles every
		// envelope has settled, so the rest is not worth emulating.
		const ClockCycle maxGap = (ClockCycle) 1 << 25;
		const ClockCycle gap = currCycle - stateTime;
		const unsigned int todo = (unsigned int) (gap > maxGap ? maxGap : gap);
		updateState(todo);
		cyclesAhead += (int) todo;
		stateTime = currCycle;
	}
	// Register accesses are preceded by rendering all whole samples up to
	// the access, so only about a sample can be left unrendered or owed here.
	// More than that means the output dropped samples, and keeping it would
	// make the following samples come from the wrong state.
	const int limit = 4 * (int) (sidCyclesPerSampleInt + 1);
	if (cyclesAhead > limit || cyclesAhead < -limit)
		cyclesAhead = 0;
}
#endif
