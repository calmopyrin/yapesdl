/*
	YAPE - Yet Another Plus/4 Emulator

	The program emulates the Commodore 264 family of 8 bit microcomputers

	This program is free software, you are welcome to distribute it,
	and/or modify it under certain conditions. For more information,
	read 'Copying'.

	(c) 2000, 2001, 2004, 2007, 2015 Attila Grósz
*/
#ifndef _TEDMEM_H
#define _TEDMEM_H

#include "types.h"
#include "mem.h"
#include "serial.h"
#include "sound.h"
#include "SaveState.h"
#include "cpu.h"

// forced inlining of the memory decoder, independent of the compiler
#if defined(_MSC_VER)
#define TED_FORCEINLINE __forceinline
#elif defined(__GNUC__)
#define TED_FORCEINLINE inline __attribute__((always_inline))
#else
#define TED_FORCEINLINE inline
#endif

#define RAMSIZE 65536
#define ROMSIZE 16384
#define SCR_HSIZE 456
#define SCR_VSIZE 312
#define TED_CLOCK (312*114*500)
#define TED_CLOCK_NTSC (262*114*600)
#define TED_REAL_CLOCK_M10      17734475
#define TED_REAL_CLOCK_NTSC_M10 14318180
// bus clock cycles per second at the frame rate the machine is paced to
#define TED_SOUND_CLOCK ((ntscMode ? TED_CLOCK_NTSC : TED_CLOCK) / 10)

#include <string.h>

#define TEXTMODE	0x00000000
#define MULTICOLOR	0x00000010
#define GRAPHMODE	0x00000020
#define EXTCOLOR	0x00000040
#define REVERSE		0x00000080
#define ILLEGAL		0x0000000F

#define DRAW_BORDER(OFFS,COL) { *((unsigned int *) (scrptr + OFFS)) = COL; };

// Draws 8 pixels at once: pixel n gets 'fg' when bit (7-n) of 'mask' is set, otherwise 'bg'.
// bitExpand8[m] holds one byte (0 or 1) per bit of m, the most significant bit first in memory
// order, so that bit * (fg ^ bg) ^ bg selects the colour in every byte lane without carries.
extern const unsigned long long *bitExpand8;
static inline void drawBits8(unsigned char *dst, unsigned int mask, unsigned int bg, unsigned int fg)
{
	const unsigned long long v = (bitExpand8[mask & 0xFF] * (unsigned long long) ((bg ^ fg) & 0xFF))
		^ ((bg & 0xFF) * 0x0101010101010101ULL);
	memcpy(dst, &v, 8);
}

class TED;
class CPU;
class KEYS;
class TAP;
class CTCBM;
class SIDsound;
struct Color;
class OPL2Sound;
class YM2149;

class TED : public CSerial , public MemoryHandler, public SoundSource, public SaveState {
  public:
	typedef void (TED::* delayedEventCallback)();
	enum {
		BLANKING_HORIZONTAL = 1,
		BLANKING_VERTICAL,
		BLANKING_FRAMESKIP = 4,
		BLANKING_TEDOFF = 8,
	};
	TED();
	virtual ~TED();
	TAP	*tap;
	virtual KEYS *getKeys() { return keys; }
	virtual void UpdateSerialState(unsigned char portval);
	virtual void Reset(unsigned int resetLevel);
	virtual void Reset() { Reset(3); };
	void soundReset();
	// read memory through memory decoder
	virtual unsigned char Read(unsigned int addr);
#ifdef BUS_EMUL
	// ReadMem() is only used inside tedmem.cpp, Read() wraps it and latches the data bus
	TED_FORCEINLINE unsigned char ReadMem(unsigned int addr);
#else
	inline unsigned char ReadMem(unsigned int addr) { return Read(addr); };
#endif
	virtual void Write(unsigned int addr, unsigned char value);
	virtual unsigned char readOpenAddressSpace(unsigned int addr);
	// read memory directly
	unsigned char readDMA(unsigned int addr) { return Ram[addr]; }
	// same as above but with writing
	void wrtDMA(unsigned int addr, unsigned char value) { Ram[addr]=value; }
	// RAM size
	static void setRamMask(unsigned int value) { RAMMask=value;}
	static void flipRamMask(void *none);
	static bool applyRamMask();
	static unsigned int getRamMask(void) { return RAMMask;}
	// are the ROMs disabled?
	bool RAMenable;
	// RAM expansions
	static unsigned int reuSizeKb;
	static void flipRamExpansion(void* none);
	static bool applyRamExpansion();
	void enableYM2149();
	static void flipYM2149(void* none);
	static bool applyYM2149();
	virtual void enableREU(unsigned int sizekb);
	// /ram/rom path/load variables
	virtual void loadroms(void);
	virtual void loadromfromfile(int nr, const char fname[512], unsigned int offset);
	static char romlopath[4][260];
	static char romhighpath[4][260];
	// snapshots
	virtual unsigned int getMachineId() { return MACHINE_264; }
	virtual const char *getChunkId(unsigned int n);
	virtual bool hasChunk(unsigned int n);
	virtual void syncState(unsigned int n, StateStream &s);
	virtual void prepareState();
	virtual void stateLoaded();
	virtual void readState();
	// runs on until the CPU is between two instructions
	virtual void prepareSave();
	// screen rendering
	// raster co-ordinates and boundaries
	unsigned int beamx, beamy;
	unsigned char *screen;
	bool render_ok;
	void texttoscreen(int x, int y, const char *scrtxt);
	void chrtoscreen(int x, int y, unsigned int scrchr);
	virtual void copyToKbBuffer(const char *text, unsigned int length = 0);
	// cursor stuff
	unsigned int crsrpos;
	int crsrphase;
	unsigned int crsrblinkon;
	// CPU class pointer
	CPU	cpuptr;
	// TED process (main loop of emulation)
	virtual void ted_process(const unsigned int continuous);

	unsigned char Ram[RAMSIZE];
	void ChangeMemBankSetup();
	void changeVideoBase();


	// timer stuff
	bool t1on, t2on, t3on;
	unsigned int timer1, timer2, timer3, t1start;

	CPU* getCpuPtr() { return &cpuptr; };
	void HookTCBM(CTCBM *pTcbmbus) { tcbmbus = pTcbmbus; };
	ClockCycle GetClockCount();
	void log(unsigned int addr, unsigned int value);
	static TED *instance() { return instance_; };
	unsigned char *getScreenData() { return screen; };
	bool enableSidCard(bool enable, unsigned int disableMask);
	static void toggleSidCard(void *v) {
		sidCardEnabled = !sidCardEnabled;
	}
	SIDsound *getSidCard();
	static void writeSoundReg(ClockCycle cycle, unsigned int reg, unsigned char value);
	void tedSoundInit(unsigned int mixingFreq);
	static void setSoundReg(unsigned int reg, unsigned char value);
	static void syncSound(StateStream &s);
	static size_t usec2cycles(unsigned long usecs) {
		return (unsigned long) (((double) masterClock) / 10000000.0f * (double) usecs);
	}
	static int getScanlinesDone() {
		return scanlinesDone;
	};
	//
	void showled(int x, int y, unsigned char onoff);
	virtual unsigned int getColorCount() { return 128; };
	virtual Color getColor(unsigned int ix);
	virtual unsigned int getCyclesPerRow() const { return SCR_HSIZE; }
	virtual unsigned int getCanvasX() const { return SCR_HSIZE; }
	virtual unsigned char *getIrqReg() { return &irqFlag; }
	virtual unsigned int getSoundClock() { return TED_SOUND_CLOCK; }
	virtual unsigned int getRealSlowClock() { return TED_REAL_CLOCK_M10 / clockDivisor / 2; }
	virtual unsigned int getEmulationLevel() { return 0; }
	virtual unsigned int getAutostartDelay() { return 70; }
	virtual unsigned int getHorizontalCount() { return ((98 + beamx) << 1) % 228; }
	virtual unsigned int getVerticalCount() { return beamy; }
	virtual unsigned short getEndLoadAddressPtr() { return 0x9D; };
	virtual unsigned short getKbBufferSizePtr() { return 0xEF; };
	virtual unsigned short getRamSize() { return (RAMMask + 1) / 1024; };
	virtual void setRamSize(unsigned short) { };
	virtual void calcSamples(short *buffer, unsigned int nrsamples);
	virtual void setFrequency(unsigned int sid_frequency);
	virtual void setSampleRate(unsigned int sampleRate_);
	virtual void triggerNMI() { /* no NMI */ };
	virtual unsigned char *getCharSetPtr();
	virtual void setNtscMode(bool on);
	virtual bool isNtscMode() { return ntscMode; };
	virtual void getVMatrixParams(unsigned int& x, unsigned int& y, unsigned int& offset, bool& caps) {
		offset = ((Ram[0xFF14] & 0xF8) << 8) + 0x400;
		caps = !!(Ram[0xFF13] & 4);
		x = 40; y = 25;
	}
	virtual bool getCaps() { return !!(Ram[0xFF13] & 4); }
	void getVideoMatrixText(unsigned char* buffer);
	unsigned int getFrameRate() { return ntscMode ? 60 : 50; }
	unsigned int getNumberOfLines() { return ntscMode ? 262 : 312; }
	void setClockStep(unsigned int originalFreq, unsigned int samplingFreq);
	//
	static unsigned int sidCardEnabled;
	static unsigned int ym2149Frequency;
	static rvar_t tedSettings[];

private:
	  KEYS *keys;

protected:
	static TED *instance_;
	CTCBM *tcbmbus;
	unsigned int loop_continuous;
	// memory variables
	unsigned char rom[4][ROMSIZE * 2];
	unsigned char *actromlo, *actromhi;
	unsigned char *mem_8000_bfff, *mem_c000_ffff, *mem_fc00_fcff;
	static unsigned int RAMMask;
	unsigned char *actram;
	unsigned char* actramBelow4000;
	// Ram expansion
	unsigned char* ramExt;
	unsigned int reuBank;
	unsigned int reuBankCount;
	unsigned int reuMemMask;
	void reuWrite(unsigned char value);
	void syncHardware(StateStream &s);
	void syncInternals(StateStream &s);
	void syncExpansion(StateStream &s);
	// I/O ports
	unsigned char prp, prddr;
	unsigned char pio1;
	// indicates if screen blank is off
	bool scrblank;
	// for vertical/horizontal smooth scroll
	unsigned int hshift, vshift;
	unsigned int nrwscr, fltscr;
	// char/color buffers
	unsigned char DMAbuf[64*3];
	unsigned char *chrbuf, *clrbuf, *tmpClrbuf;
	// rendering functions
	void	(TED::*scrmode)();
	inline void	hi_text();
	void	mc_text();
	void 	mc_text_rvs();
	void	ec_text();
	void	mcec();
	void	rv_text();
	void	hi_bitmap();
	void	mc_bitmap();
	void	renderPixelsGeneric(unsigned char msk, unsigned char chr, unsigned char charcol);
	void	test_mode();
	void	illegalbank();
	void	render(const int scrmode);
	bool	charrom;
	int		rvsmode, grmode, ecmode;
	int		scrattr, charbank;
	void	changeCharsetBank();
	void	changeBitmapBank();
	bool	checkIllegalScreenMode();
	void	checkScreenArea();
	unsigned char getBusData();

	// border color
	unsigned int framecol;
	// various memory pointers
	unsigned char *charrombank, *charrambank;
	unsigned char *grbank;
	unsigned char *scrptr, *endptr;
	unsigned int fastmode, irqline;
	unsigned char hcol[2], mcol[4], ecol[4], bmmcol[4], *cset;
	//
	static bool				vertSubIncrAllowed;
	static unsigned int		vertSubCount;
	static int				x;
	static unsigned char	*VideoBase;

	static unsigned int masterClock;
	static ClockCycle CycleCounter;
	static bool ScreenOn, attribFetch, dmaAllowed, externalFetchWindow;
	static bool SideBorderFlipFlop, CharacterWindow;
	static unsigned int BadLine;
	static unsigned int	clockingState;
	static unsigned int	CharacterCount, CharacterCountReload, dmaFetchCountStart;
	static bool VertSubActive;
	static unsigned int	CharacterPosition;
	static unsigned int	CharacterPositionReload;
	static ClockCycle characterPositionReloadCycle;
	static unsigned int	TVScanLineCounter;
	static unsigned int blankingState;
	static bool aligned_write;
	unsigned int aw_value;
	delayedEventCallback alignedWriteFunctor;
	// the n-th action a write can be delayed to, NULL after the last one
	virtual delayedEventCallback getDelayedAction(unsigned int n);
	void syncDelayedAction(StateStream &s);
	void syncBeam(StateStream &s);
	// serial port and tape motor bits written last
	unsigned char serialPortLatch;
	static unsigned int ff1d_latch;
	static bool charPosLatchFlag;
	static bool endOfScreen;
	static bool delayedDMA;
	static bool displayEnable;
	static unsigned int retraceScanLine;
	static unsigned int scanLineOffset;
	static int scanlinesDone;
	static bool ntscMode;
	static bool hsyncStarted;
	static unsigned char dataBus;
	static unsigned int busHist;
	//
	void doDMA( unsigned char *Buf, unsigned int Offset  );
	SIDsound *sidCard;
	OPL2Sound* soundX = NULL;
	YM2149* ym2149 = NULL;
	//
	void doHRetrace();
	void doVRetrace();
	void newLine();
	inline void drawEmptyArea(unsigned int xScr, int todo) {
		unsigned char a;
		switch (scrattr & 0xF0) {
		case GRAPHMODE:
			if (scrattr & MULTICOLOR) {
				a = mcol[0];
			}
			else {
				unsigned char chr = chrbuf[x];
				unsigned char clr = clrbuf[x];
				a = (chr & 0x0F) | (clr & 0x70);
			}
			break;
		default:
			a = mcol[0];
			if (!(scrattr & (GRAPHMODE | MULTICOLOR | EXTCOLOR)) && crsrblinkon
				&& (((crsrpos - (x == 0)) & 0x3FF) == 0x3FF))
				a = 0;
			break;
		}
		for (int i = 0; i < todo; i++)
			scrptr[i + xScr] = a;
	}
	void setAlignedWrite(delayedEventCallback ftor, unsigned int value) {
		alignedWriteFunctor = ftor;
		aw_value = value;
	}
	void writeHorizontalCount() {
		beamx = aw_value;
	}
	void writeSerialPort() {
		serialPort[0] = aw_value & 0xFF;
		updateSerialDevices(serialPort[0]);
	}
	void writeHorizShift() {
		unsigned int oldXscr = hshift;
		hshift = aw_value & 7;
		if (CharacterWindow && !blankingState) {
			int todo = hshift - oldXscr;
			if (0 < todo) {
				drawEmptyArea(oldXscr, todo);
			}
		}
	}
	void writeVerticalSubCount() {
		vertSubCount = aw_value & 7;
	}
	inline void writeVerticalCount(unsigned int oldbeamy)
	{
		// latch is updated in cycle 112
		if (beamx == 112)
			ff1d_latch = beamy + 1;
		else if (beamx == 113) {
			checkScreenArea();
		}
		if (beamy == 205) {
			if (!dmaFetchCountStart)
				CharacterCountReload = 0x03FF;
		} 
		// raster IRQ is edge triggered
		if (beamy == irqline && oldbeamy != irqline) {
			Ram[0xFF09] |= ((Ram[0xFF0A] & 2) << 6) | 2;
			irqFlag |= Ram[0xFF09] & 0x80;
		}
	}
	static unsigned int clockDivisor;
	//
	void updateSerialDevices(unsigned char newAtn);
	//
	static const int hue(unsigned int i)
	{
		const int HUE[16] = { -2, -1,
		/*RED*/	103, /*CYAN	*/ 283,
		/*MAGENTA*/	53,/*GREEN*/ 241, /*BLUE*/347,
		/*YELLOW*/ 167,/*ORANGE*/123, /*BROWN*/	148,
		/*YLLW-GRN*/ 195, /*PINK*/ 83, /*BLU-GRN*/ 265,
		/*LT-BLU*/ 323, /*DK-BLU*/ /*23 original, but wrong...*/ 0, /*LT-GRN	*/ 213};
		return HUE[i];
	}
	static const double luma(unsigned int i)
	{
		/*
			Luminance Voltages
		*/
		const double luma[9] = { 2.00, 2.4, 2.55, 2.7, 2.9, 3.3, 3.6, 4.1, 4.95 };
		return luma[i + 1];
	}
};

class TEDFAST : public TED {
public:
	TEDFAST();
	virtual void ted_process(const unsigned int continuous);
	virtual void process_debug(unsigned int continuous);
	virtual unsigned int getEmulationLevel() { return 1; }
	virtual void syncState(unsigned int n, StateStream &s);
protected:
	virtual unsigned int getHorizontalCount();
private:
	bool endOfDMA;
	inline void countTimers(unsigned int clocks);
	inline void dmaLineBased();
	inline void renderLine();
};

#define theTed TED::instance()

#endif //_TEDMEM_H
