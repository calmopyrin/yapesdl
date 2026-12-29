#pragma once

#include <cstdio>
#include "types.h"

/*
	YSS1 snapshot file. All values are little endian and of a fixed size.

	header:  "YSS1", format version (u16), machine (u16), length (u32) and
	         CRC-32 (u32) of everything that follows the header
	chunks:  id (4 characters), version (u16), unit (u16), length (u32), data

	A reader skips the chunks it does not know. New fields go to the end of a
	chunk: a reader ignores what is left over at the end, and keeps the value a
	field had before when the chunk ends too early. The version of a chunk only
	changes if the meaning of existing fields does.
	See Snapshot.txt for the contents of the chunks.
*/

// The data of one chunk, being written or read. The same calls do both.
class StateStream {
public:
	StateStream();	// for writing
	StateStream(const unsigned char *data, unsigned int length);	// for reading
	~StateStream();
	bool isLoading() const { return loading; }
	bool isOk() const { return ok; }
	const unsigned char *getData() const { return buffer; }
	unsigned int getLength() const { return length; }

	template<typename T> void u8(T &v) { sync(v, 1); }
	template<typename T> void u16(T &v) { sync(v, 2); }
	template<typename T> void u32(T &v) { sync(v, 4); }
	// Values used as an index or offset: anything above the limit is replaced
	// while reading, so that a bad file cannot reach outside the buffers.
	template<typename T> void u8(T &v, unsigned int limit, unsigned int other = 0) { sync(v, 1); check(v, limit, other); }
	template<typename T> void u16(T &v, unsigned int limit, unsigned int other = 0) { sync(v, 2); check(v, limit, other); }
	template<typename T> void u32(T &v, unsigned int limit, unsigned int other = 0) { sync(v, 4); check(v, limit, other); }
	void u64(ClockCycle &v);
	void flag(bool &v);
	void bytes(void *p, unsigned int size);
	// zero terminated string in a buffer of the given size
	void text(char *p, unsigned int size);

private:
	StateStream(const StateStream &);
	StateStream &operator=(const StateStream &);
	bool put(unsigned int value, unsigned int size);
	bool get(unsigned int &value, unsigned int size);
	bool reserve(unsigned int size);
	bool available(unsigned int size);
	template<typename T> void sync(T &v, unsigned int size) {
		if (loading) {
			unsigned int value;
			if (get(value, size))
				v = (T) value;
		} else
			put((unsigned int) v, size);
	}
	template<typename T> void check(T &v, unsigned int limit, unsigned int other) {
		if (loading && (unsigned int) v > limit)
			v = (T) other;
	}
	bool loading;
	bool ok;
	unsigned char *buffer;
	unsigned int length;
	unsigned int pos;
	unsigned int allocated;
};

class SaveState :
	public LinkedList<SaveState>
{
public:
	enum { MACHINE_NONE = 0, MACHINE_264 = 1, MACHINE_C64 = 2, MACHINE_VIC20 = 3 };

	SaveState();
	virtual ~SaveState();
	static bool openSnapshot(const char *fname, bool isWrite);
	// why the last openSnapshot() failed or what it could not restore, empty if all is well
	static const char *getMessage() { return message; }
	static void setMessage(const char *msg);
	static unsigned int crc32(const unsigned char *data, unsigned int length, unsigned int crc = 0);

	// id of the component in YSS0 files
	void setId(const char *id);
	char *getId() { return componentName; }
	static SaveState *findId(const char *id);
	// tells components of the same kind apart: the device number of a drive
	void setUnit(unsigned int unit) { stateUnit = unit; }

	// The machine a component stands for, MACHINE_NONE for any other part.
	virtual unsigned int getMachineId() { return MACHINE_NONE; }
	// Id of the n-th chunk of the component, NULL after the last one. The first
	// chunk of the machine has to be present in the file.
	virtual const char *getChunkId(unsigned int n) = 0;
	// false: there is nothing to save in this chunk at the moment
	virtual bool hasChunk(unsigned int n) { return true; }
	// Writes or reads the n-th chunk.
	virtual void syncState(unsigned int n, StateStream &s) = 0;
	// Called for the machine before saving, to get to a point that suits a snapshot.
	virtual void prepareSave() {}
	// Called for all components before anything is read: back to a known state.
	virtual void prepareState() {}
	// Called for all components after everything has been read: whatever follows
	// from the state (pointers and so on) is set up here.
	virtual void stateLoaded() {}

protected:
	// reads the component's chunk of a YSS0 file
	virtual void readState() {}
	static size_t readVar(void *p, size_t size);
private:
	static bool saveSnapshot(const char *fname);
	static bool loadSnapshot(const char *fname);
	static bool loadChunks(const unsigned char *data, unsigned int length, unsigned int machineId);
	static bool loadOldSnapshot(const char *fname, const unsigned char *data, unsigned int length);
	static SaveState *findChunk(const unsigned char *id, unsigned int unit, unsigned int &n);
	static SaveState *findMachine();
	static FILE *ssfp;
	static char message[128];
	char componentName[8];
	unsigned int stateUnit;
};
