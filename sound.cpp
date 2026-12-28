#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "sound.h"
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

//#define LOG_AUDIO
#ifndef __EMSCRIPTEN__
#define AUDIO_CALLBACK
#endif

#define SND_BUF_MAX_READ_AHEAD bufferMaxLeadInFrags
#define SND_LATENCY_IN_FRAGS bufferLatencyInFrags

// SDL specific
static SDL_AudioDeviceID dev;
static SDL_AudioSpec obtained, *audiohwspec = NULL;
//
static const unsigned int bufLenInMsec[] = { 20, 50, 100, 200, 10 };
static unsigned int bufLenIndex = 0;
#ifdef __EMSCRIPTEN__
// The main loop keeps the queue around WEB_QUEUE_TARGET_FRAGS, so topping it up
// and dropping samples are only needed after a stall.
#define WEB_MIN_BUFFER_LENGTH 2048
#define WEB_QUEUE_TARGET_FRAGS 2
static int bufferLatencyInFrags = 1;
static int bufferMaxLeadInFrags = 8;
static int bufferSkipLimitInFrags = 6;
#else
static int bufferLatencyInFrags = 2;
static int bufferMaxLeadInFrags = 5;
static int bufferSkipLimitInFrags = 2;
#endif
static unsigned int BufferLengthInMsec = 20;
//
static unsigned int	MixingFreq = SAMPLE_FREQ;
static unsigned int BufferLength;
static unsigned int	sndBufferPos;

static short *mixingBuffer = NULL;
static short *sndRingBuffer = NULL;
static unsigned int sndWriteBufferIndex;
static unsigned int sndPlayBufferIndex;
static short *sndWriteBufferPtr = NULL;
static short *sndPlayBufferPtr = NULL;
static short lastSample;
static ClockCycle		lastUpdateCycle;
static unsigned int		lastSamplePos;

unsigned int SoundSource::sampleRate = SAMPLE_FREQ;
static unsigned int soundEnabled = 1;
static unsigned int soundPaused = 0;

void SoundSource::bufferFill(unsigned int nrsamples, short* buffer, bool ahead)
{
	void (SoundSource:: * render)(short*, unsigned int) =
		ahead ? &SoundSource::calcSamplesAhead : &SoundSource::calcSamples;

	SoundSource* cb = SoundSource::getRoot();
	if (cb && !soundPaused) {
		(cb->*render)(buffer, nrsamples);
		cb = cb->getNext();
	} else {
		memset(buffer, 0, nrsamples * 2);
		holdAll();
		return;
	}
	// multiple sources
	while (cb) {
		int i = nrsamples - 1;
		(cb->*render)(mixingBuffer, nrsamples);
		do {
			buffer[i] += mixingBuffer[i];
		} while (i--);
		cb = cb->getNext();
	}
}

void SoundSource::skipAll(unsigned int nrsamples)
{
	for (SoundSource *cb = getRoot(); cb; cb = cb->getNext())
		cb->skipSamples(nrsamples);
}

void SoundSource::setRenderLimitAll(ClockCycle cycle, unsigned int frq)
{
	for (SoundSource *cb = getRoot(); cb; cb = cb->getNext())
		cb->setRenderLimit(cycle, frq);
}

void SoundSource::holdAll()
{
	for (SoundSource *cb = getRoot(); cb; cb = cb->getNext())
		cb->holdSamples();
}

static void add_new_frag()
{
#ifndef AUDIO_CALLBACK
	SDL_QueueAudio(dev, sndWriteBufferPtr, BufferLength * 2);
#endif
	sndWriteBufferIndex++;
	sndWriteBufferPtr = sndRingBuffer
		+ (BufferLength * (sndWriteBufferIndex % SND_BUF_MAX_READ_AHEAD));
}

static void delete_frag()
{
	sndPlayBufferIndex++;
	sndPlayBufferPtr = sndRingBuffer
		+ (BufferLength * (sndPlayBufferIndex % SND_BUF_MAX_READ_AHEAD));
}

static int getLeadInFrags()
{
#ifdef AUDIO_CALLBACK
	return (int) (sndWriteBufferIndex - sndPlayBufferIndex);
#else
	unsigned int b = SDL_GetQueuedAudioSize(dev);
	return (int) (b / (BufferLength << 1));
#endif
}

static void fragmentDone()
{
	int lead_in_frags = getLeadInFrags();
#ifdef LOG_AUDIO
	printf("Lead in frags: %i\n", lead_in_frags);
#endif

	while (lead_in_frags < SND_LATENCY_IN_FRAGS) {
#ifdef LOG_AUDIO
		fprintf(stderr, "   adding an extra frag.\n");
#endif
		SoundSource::bufferFill(BufferLength, sndWriteBufferPtr, true);
		add_new_frag();
		lead_in_frags++;
	}
}

static void audioCallback(void *userdata, Uint8 *stream, int len)
{
	if (sndPlayBufferIndex < sndWriteBufferIndex) {
		if (len > (int)(BufferLength*2))
			len = BufferLength * 2;
		memcpy(stream, sndPlayBufferPtr, len);
		lastSample = sndPlayBufferPtr[len/2 - 1];
		delete_frag();
	} else {
		short *buf = (short *) stream;
		len /= 2;
		do {
			*buf++ = lastSample;
		} while(--len);
	}
#ifdef LOG_AUDIO
	fprintf(stderr, "Playing a frag (%i).\n", getLeadInFrags());
#endif
}

static void updateAudio(unsigned int nrsamples)
{
	// SDL openaudio failed?
	if (!sndWriteBufferPtr) {
		SoundSource::skipAll(nrsamples);
		return;
	}

	if (sndBufferPos + nrsamples >= BufferLength) {
		if (getLeadInFrags() > bufferSkipLimitInFrags) {
#ifdef LOG_AUDIO
			fprintf(stderr, "Skipping a frag.\n");
#endif
			SoundSource::holdAll();
		} else {
			// Finish pending buffer...
			SoundSource::bufferFill(BufferLength - sndBufferPos, sndWriteBufferPtr + sndBufferPos);
			add_new_frag();
			if ((sndBufferPos = (sndBufferPos + nrsamples) % BufferLength))
				SoundSource::bufferFill(sndBufferPos, sndWriteBufferPtr);
			fragmentDone();
		}
	} else if (nrsamples) {
		SoundSource::bufferFill(nrsamples, sndWriteBufferPtr + sndBufferPos);
		sndBufferPos += nrsamples;
	}
	//_ASSERT(sndBufferPos <= BufferLength);
}

static inline unsigned int getNrOfSamplesToGenerate(ClockCycle clock, unsigned int deviceFrq)
{
	// OK this should really be INT but I'm tired right now
	const unsigned int samplePos = (unsigned int) ((double) clock * (double) MixingFreq / deviceFrq);
	unsigned int samplesToDo = samplePos - lastSamplePos;
	//fprintf( stderr, "Sound: %i cycles/%f samples\n", clock, (double) clock * (double) MixingFreq / deviceFrq);
	// 'clock' might have been reset but 'lastSamplePos' not!
	if (lastSamplePos > samplePos)
		samplesToDo = 0;
	return samplesToDo;
}

void flushBuffer(ClockCycle cycle, unsigned int frq)
{
	unsigned int samplesToDo = getNrOfSamplesToGenerate(cycle, frq);
	if (samplesToDo) {
		SoundSource::setRenderLimitAll(cycle, frq);
		updateAudio(samplesToDo);
		lastUpdateCycle = cycle;
		lastSamplePos += samplesToDo;
	}
}

static unsigned int calibrateAudioBufferSize(unsigned int msec, unsigned int sampleRate)
{
#ifdef __EMSCRIPTEN__
	// Emscripten needs a buffer with a size of a power of 2
	double x = msec * sampleRate / 1000.0;
	return (unsigned int)pow(2, ceil(log(x) / log(2)));
#elif defined(_WIN32)
	return (sampleRate / (1000 / msec));
#else
	// Linux needs a buffer with a size of a factor of 512?
	// 512 1024 2048 4096
	double x = msec * sampleRate / 1000.0;
	return (unsigned int)(x / 1024.0 + 0.5) * 1024;
#endif
}

// the sample position follows the emulated clock, so it has to restart
// together with it
void sound_reset_clock()
{
	lastUpdateCycle = 0;
	lastSamplePos = 0;
}

ClockCycle sound_get_clock()
{
	return lastUpdateCycle;
}

void sound_set_clock(ClockCycle cycle, ClockCycle now, unsigned int frq)
{
	// everything from there on is rendered at once
	if (cycle > now || now - cycle > frq / 10)
		cycle = now;
	lastUpdateCycle = cycle;
	lastSamplePos = 0;
	lastSamplePos = getNrOfSamplesToGenerate(cycle, frq);
}

// Emscripten requires audio buffers to be cleaned when stopped
void sound_reset()
{
	for (unsigned int i = 0; i < SND_BUF_MAX_READ_AHEAD * BufferLength; i++)
		sndRingBuffer[i] = audiohwspec->silence;
}

void init_audio(unsigned int sampleFrq)
{
	SDL_AudioSpec desired;

	if (sampleFrq < 11025 || sampleFrq > 192000) sampleFrq = SAMPLE_FREQ;
	MixingFreq = sampleFrq;

	BufferLengthInMsec = bufLenInMsec[bufLenIndex];
	BufferLength = calibrateAudioBufferSize(BufferLengthInMsec, MixingFreq);
	if (BufferLength < 512) BufferLength = 512;
#ifdef __EMSCRIPTEN__
	if (BufferLength < WEB_MIN_BUFFER_LENGTH) BufferLength = WEB_MIN_BUFFER_LENGTH;
#endif

	desired.freq		= MixingFreq;
	desired.format		= AUDIO_S16;
	desired.channels	= 1;
	desired.samples		= BufferLength;
	desired.callback	= 
#ifdef AUDIO_CALLBACK
		audioCallback;
#else
		NULL;
#endif
	desired.userdata	= NULL;
	desired.size		= desired.channels * desired.samples * sizeof(Sint16);
	desired.silence		= 0x00;

	dev = SDL_OpenAudioDevice(NULL, 0, &desired, &obtained, 0); // SDL_AUDIO_ALLOW_SAMPLES_CHANGE
	if (!dev) {
		fprintf(stderr, "SDL_OpenAudioDevice failed!\n");
		return;
	} else {
		fprintf(stderr, "SDL_OpenAudioDevice success!\n");
		fprintf(stderr, "Using audio driver : %s\n", SDL_GetCurrentAudioDriver());
		audiohwspec = &obtained;
	}
	fprintf(stderr, "Obtained mixing frequency: %u\n", audiohwspec->freq);
	fprintf(stderr, "Obtained audio format: %04X\n", audiohwspec->format);
	fprintf(stderr, "Obtained channel number: %u\n", audiohwspec->channels);
	fprintf(stderr, "Obtained audio buffer size: %u\n", audiohwspec->size);
	fprintf(stderr, "Obtained sample buffer size: %u\n", audiohwspec->samples);
	fprintf(stderr, "Obtained silence value: %u\n", audiohwspec->silence);

	MixingFreq = audiohwspec->freq;
	BufferLength = audiohwspec->samples;
	mixingBuffer = new short[BufferLength];
	if (!mixingBuffer)
		return;

	sndRingBuffer = new short[SND_BUF_MAX_READ_AHEAD * BufferLength];
	for(unsigned int i = 0; i < SND_BUF_MAX_READ_AHEAD * BufferLength; i++)
		sndRingBuffer[i] = audiohwspec->silence;
	sndWriteBufferIndex = SND_LATENCY_IN_FRAGS;
	sndPlayBufferIndex = 0;
	sndWriteBufferPtr = sndRingBuffer + BufferLength * SND_LATENCY_IN_FRAGS;
	sndPlayBufferPtr = sndRingBuffer;

	sndBufferPos = 0;
	lastSample = 0;
	lastUpdateCycle = 0;
	lastSamplePos = 0;
	sound_resume();
}

#ifdef __EMSCRIPTEN__
double sound_frame_scale()
{
	static double level = -1.0; // smoothed queue length in samples

	// the queue is only drained while the browser lets the sound play
	const bool playing = sndWriteBufferPtr && soundEnabled && !soundPaused && EM_ASM_INT({
		var sdl = Module["SDL2"];
		return sdl && sdl.audioContext && sdl.audioContext.state === "running" ? 1 : 0;
	});
	if (!playing) {
		level = -1.0;
		return 1.0;
	}
	const double target = (double) (WEB_QUEUE_TARGET_FRAGS * BufferLength);
	const double queued = SDL_GetQueuedAudioSize(dev) / 2 + sndBufferPos;
	level = level < 0.0 ? queued : level * 0.95 + queued * 0.05;
	// almost empty: catch up quickly
	if (queued < target / 4)
		return 0.97;
	// otherwise stay within 0.5%, which does not change the pitch audibly
	const double adjust = (level - target) / (10.0 * MixingFreq);
	return 1.0 + (adjust > 0.005 ? 0.005 : adjust < -0.005 ? -0.005 : adjust);
}
#endif

void sound_pause()
{
#ifdef __EMSCRIPTEN__
	soundPaused = 1;
#else
	SDL_PauseAudioDevice(dev, 1);
#endif
}

void sound_resume()
{
	soundPaused = 0;
	SDL_PauseAudioDevice(dev, !soundEnabled);
}

static void setSourcesSampleRate(unsigned int newFreq)
{
	SoundSource* cb = SoundSource::getRoot();
	while (cb) {
		cb->setSampleRate(newFreq);
		cb = cb->getNext();
	}
	SoundSource::setSamplingRate(newFreq);
}

void sound_change_freq(unsigned int &newFreq)
{
	close_audio();
	init_audio(newFreq);
	newFreq = audiohwspec->freq;
	setSourcesSampleRate(newFreq);
}

void open_audio()
{
	init_audio(MixingFreq);
	if (MixingFreq != SoundSource::getSamplingRate())
		setSourcesSampleRate(MixingFreq);
}

void close_audio()
{
	SDL_PauseAudioDevice(dev, 1);
	SDL_CloseAudioDevice(dev);
	delete[] sndRingBuffer;
	sndRingBuffer = NULL;
	delete[] mixingBuffer;
	mixingBuffer = NULL;
}

//-- sound options management

static void flipAudioBufferSize(void *none)
{
	const unsigned int arraySize = sizeof(bufLenInMsec) / sizeof(bufLenInMsec[0]);
	close_audio();
	bufLenIndex = (bufLenIndex + 1) % arraySize;
	init_audio(MixingFreq);
}

#ifndef __EMSCRIPTEN__
static bool applyAudioBufferLength()
{
	const unsigned int arraySize = sizeof(bufLenInMsec) / sizeof(bufLenInMsec[0]);

	for (unsigned int i = 0; i < arraySize; i++) {
		if (bufLenInMsec[i] == BufferLengthInMsec) {
			bufLenIndex = i;
			if (dev) {
				close_audio();
				init_audio(MixingFreq);
			}
			return true;
		}
	}
	return false;
}

// The device may give another rate than requested
static bool applyAudioFrequency()
{
	if (MixingFreq < 11025 || MixingFreq > 192000)
		return false;
	if (dev)
		sound_change_freq(MixingFreq);
	return true;
}
#endif

static void flipAudioFrequency(void *none)
{
	const unsigned int frq[] = { 96000, 192000, 48000, 44100, 22050 };
	const unsigned int current = MixingFreq;
	const unsigned int entries = sizeof(frq) / sizeof(frq[0]);
	int i = entries;
	bool found;

	do {
		i -= 1;
		found = frq[i] == current;
	} while (i && !found);
	i = (i + 1) % entries;
	unsigned int rate = frq[i];
	sound_change_freq(rate);
}

rvar_t soundSettings[] = {
	{ "Sound enabled", "SoundOn", NULL, &soundEnabled, RVAR_TOGGLE, NULL },
#ifndef __EMSCRIPTEN__
	{ "Audio frequency", "SoundFrequency", flipAudioFrequency, &MixingFreq, RVAR_INT, NULL, applyAudioFrequency },
	{ "Audio buffer length in msec", "AudioBufferLength", flipAudioBufferSize, &BufferLengthInMsec, RVAR_INT, NULL, applyAudioBufferLength },
#endif
	{ "", "", NULL, NULL, RVAR_NULL, NULL }
};
