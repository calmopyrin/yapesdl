#ifndef _KEYBOARD_H
#define _KEYBOARD_H

#include "types.h"

class KEYS {
	protected:
		unsigned char joybuffer[256];
		unsigned char joy_trans(unsigned char r);
		//
		static unsigned int nrOfJoys;
		static SDL_GameController *sdlJoys[2];
		static unsigned int joystickScanCodes[][5];
		static unsigned char paddleValueX;
		unsigned char getPcJoyState(unsigned int joyNr, unsigned int activeJoy);
		unsigned char latched;
		unsigned char keyReadMatrixRow(unsigned int r);
		unsigned char blockMask;
		virtual unsigned int fireButtonIndex(unsigned int a) const { return 6 + a; };

	public:
		KEYS();
		virtual ~KEYS();
		static void initPcJoys();
		static void closePcJoys();
		void latch(unsigned int keyrow, unsigned int joyrow);
		unsigned char feedkey(unsigned char latch);
		unsigned char feedjoy(unsigned char latch);
		void empty(void);
		static void swapjoy(void *none);
		static unsigned int activejoy;
		static unsigned int joystickScanCodeIndex;
		static const char *activeJoyTxt() {
			const char *txt[] = { "NONE", "PORT1", "PORT2", "BOTH" };
			return txt[activejoy];
		}
		static void swapKeyset(void *none);
		static const char *activeJoyKeyset() {
			const char *txt[] = { "NUMPAD24680", "ARROWS+LSHIFT", "WASD+RShift" };
			return txt[joystickScanCodeIndex];
		}
		// the latched keys, without the mask of block()
		unsigned char getLatch() const { return latched; }
		void setLatch(unsigned char value) { latched = value; }
		unsigned char readLatch() { return latched | blockMask; };
		void block(bool isBlocked) { blockMask = isBlocked ? 0xFF : 0x00; };
		static void setPaddleValue(int value);
		static unsigned char readPaddleAxis(unsigned short axis);
		static unsigned char readPaddleFireButton(unsigned int paddleID);
		unsigned char readSidcardJoyport();
};

extern rvar_t inputSettings[];

#endif // _KEYBOARD_H
