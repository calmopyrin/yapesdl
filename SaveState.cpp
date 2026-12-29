#include <cstdlib>
#include <cstring>
#include "SaveState.h"

static const char SSSTRING_OLD[] = "YSS0";
static const char SSSTRING[] = "YSS1";
static const unsigned int FORMAT_VERSION = 1;
static const unsigned int CHUNK_VERSION = 1;
static const unsigned int HEADER_SIZE = 16;
static const unsigned int CHUNK_HEADER_SIZE = 12;
// far above anything the machines can have
static const long MAX_FILE_SIZE = 64 * 1024 * 1024;

FILE *SaveState::ssfp = NULL;
char SaveState::message[128] = "";

static inline unsigned int get16(const unsigned char *p)
{
	return p[0] | (p[1] << 8);
}

static inline unsigned int get32(const unsigned char *p)
{
	return get16(p) | (get16(p + 2) << 16);
}

static inline void put16(unsigned char *p, unsigned int v)
{
	p[0] = (unsigned char) v;
	p[1] = (unsigned char) (v >> 8);
}

static inline void put32(unsigned char *p, unsigned int v)
{
	put16(p, v);
	put16(p + 2, v >> 16);
}

//--------------------------------------------------------------
// the data of a chunk
//--------------------------------------------------------------

StateStream::StateStream() : loading(false), ok(true), buffer(NULL), length(0), pos(0), allocated(0)
{
}

StateStream::StateStream(const unsigned char *data, unsigned int len)
	: loading(true), ok(true), buffer(const_cast<unsigned char*>(data)), length(len), pos(0), allocated(0)
{
}

StateStream::~StateStream()
{
	if (!loading)
		free(buffer);
}

// writing: makes room
bool StateStream::reserve(unsigned int size)
{
	if (length + size > allocated) {
		const unsigned int newSize = (length + size) * 2 + 256;
		unsigned char *p = (unsigned char *) realloc(buffer, newSize);
		if (!p) {
			ok = false;
			return false;
		}
		buffer = p;
		allocated = newSize;
	}
	return true;
}

// reading: a chunk that ends here has nothing for the fields after it either
bool StateStream::available(unsigned int size)
{
	if (length - pos >= size)
		return true;
	pos = length;
	return false;
}

bool StateStream::put(unsigned int value, unsigned int size)
{
	if (!reserve(size))
		return false;
	while (size--) {
		buffer[length++] = (unsigned char) value;
		value >>= 8;
	}
	return true;
}

bool StateStream::get(unsigned int &value, unsigned int size)
{
	if (!available(size))
		return false;
	value = 0;
	for (unsigned int i = 0; i < size; i++)
		value |= (unsigned int) buffer[pos++] << (i * 8);
	return true;
}

void StateStream::u64(ClockCycle &v)
{
	unsigned int lo = (unsigned int) v, hi = (unsigned int) (v >> 32);

	if (loading && !available(8))
		return;
	sync(lo, 4);
	sync(hi, 4);
	v = ((ClockCycle) hi << 32) | lo;
}

void StateStream::flag(bool &v)
{
	unsigned int value = v ? 1 : 0;

	sync(value, 1);
	v = value != 0;
}

void StateStream::bytes(void *p, unsigned int size)
{
	if (loading) {
		if (available(size)) {
			memcpy(p, buffer + pos, size);
			pos += size;
		}
	} else if (reserve(size)) {
		memcpy(buffer + length, p, size);
		length += size;
	}
}

void StateStream::text(char *p, unsigned int size)
{
	unsigned int len = loading ? 0 : (unsigned int) strlen(p);

	sync(len, 2);
	if (!loading) {
		bytes(p, len);
	} else if (available(len)) {
		// one that does not fit would be cut to something else
		if (len >= size) {
			p[0] = 0;
		} else {
			memcpy(p, buffer + pos, len);
			p[len] = 0;
		}
		pos += len;
	}
}

//--------------------------------------------------------------
// the components of the machine
//--------------------------------------------------------------

SaveState::SaveState() : stateUnit(0)
{
	componentName[0] = 0;
	add(this);
}

SaveState::~SaveState()
{
	remove(this);
}

void SaveState::setId(const char *id)
{
	strncpy(componentName, id, sizeof(componentName) - 1);
	componentName[sizeof(componentName) - 1] = 0;
}

SaveState *SaveState::findId(const char *id)
{
	SaveState *ss = SaveState::getRoot();
	while (ss) {
		if (!strncmp(ss->getId(), id, 4))
			return ss;
		ss = ss->getNext();
	}
	return NULL;
}

SaveState *SaveState::findMachine()
{
	SaveState *ss = SaveState::getRoot();
	while (ss && ss->getMachineId() == MACHINE_NONE)
		ss = ss->getNext();
	return ss;
}

SaveState *SaveState::findChunk(const unsigned char *id, unsigned int unit, unsigned int &n)
{
	for (SaveState *ss = SaveState::getRoot(); ss; ss = ss->getNext()) {
		if (ss->stateUnit != unit)
			continue;
		const char *chunkId;
		for (n = 0; (chunkId = ss->getChunkId(n)) != NULL; n++) {
			if (!memcmp(chunkId, id, 4))
				return ss;
		}
	}
	return NULL;
}

void SaveState::setMessage(const char *msg)
{
	strncpy(message, msg, sizeof(message) - 1);
	message[sizeof(message) - 1] = 0;
	if (message[0])
		fprintf(stderr, "Snapshot: %s\n", message);
}

unsigned int SaveState::crc32(const unsigned char *data, unsigned int length, unsigned int crc)
{
	static const unsigned int table[16] = {
		0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4, 0x4DB26158, 0x5005713C,
		0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C, 0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C
	};

	crc = ~crc;
	while (length--) {
		crc ^= *data++;
		crc = (crc >> 4) ^ table[crc & 15];
		crc = (crc >> 4) ^ table[crc & 15];
	}
	return ~crc;
}

bool SaveState::openSnapshot(const char *fname, bool isWrite)
{
	setMessage("");
	return isWrite ? saveSnapshot(fname) : loadSnapshot(fname);
}

bool SaveState::saveSnapshot(const char *fname)
{
	StateStream file;
	unsigned char header[HEADER_SIZE];
	SaveState *machine = findMachine();

	if (!machine)
		return false;
	machine->prepareSave();
	for (SaveState *ss = SaveState::getRoot(); ss; ss = ss->getNext()) {
		const char *id;
		for (unsigned int n = 0; (id = ss->getChunkId(n)) != NULL; n++) {
			if (!ss->hasChunk(n))
				continue;
			StateStream chunk;
			unsigned char head[CHUNK_HEADER_SIZE];

			ss->syncState(n, chunk);
			memcpy(head, id, 4);
			put16(head + 4, CHUNK_VERSION);
			put16(head + 6, ss->stateUnit);
			put32(head + 8, chunk.getLength());
			file.bytes(head, CHUNK_HEADER_SIZE);
			if (chunk.getLength())
				file.bytes(const_cast<unsigned char*>(chunk.getData()), chunk.getLength());
			if (!chunk.isOk() || !file.isOk()) {
				setMessage("out of memory");
				return false;
			}
		}
	}
	memcpy(header, SSSTRING, 4);
	put16(header + 4, FORMAT_VERSION);
	put16(header + 6, machine->getMachineId());
	put32(header + 8, file.getLength());
	put32(header + 12, crc32(file.getData(), file.getLength()));

	FILE *fp = fopen(fname, "wb");
	bool written = false;
	if (fp) {
		written = fwrite(header, HEADER_SIZE, 1, fp) == 1 && fwrite(file.getData(), file.getLength(), 1, fp) == 1;
		// a full disk may only show up here
		if (fclose(fp))
			written = false;
	}
	if (!written)
		setMessage("cannot write file");
	return written;
}

bool SaveState::loadSnapshot(const char *fname)
{
	FILE *fp = fopen(fname, "rb");
	unsigned char *data = NULL;
	unsigned int length = 0;
	bool loaded = false;

	if (!fp) {
		setMessage("cannot open file");
		return false;
	}
	if (!fseek(fp, 0, SEEK_END)) {
		const long size = ftell(fp);
		if (size >= 4 && size <= MAX_FILE_SIZE && !fseek(fp, 0, SEEK_SET)) {
			data = (unsigned char *) malloc(size);
			if (data && fread(data, 1, size, fp) == (size_t) size)
				length = (unsigned int) size;
		}
	}
	fclose(fp);

	if (length >= 4 && !memcmp(data, SSSTRING_OLD, 4)) {
		loaded = loadOldSnapshot(fname, data, length);
	} else if (length < HEADER_SIZE || memcmp(data, SSSTRING, 4)) {
		setMessage("not a snapshot file");
	} else if (get16(data + 4) > FORMAT_VERSION) {
		setMessage("made by a newer version");
	} else if (get32(data + 8) != length - HEADER_SIZE
			|| get32(data + 12) != crc32(data + HEADER_SIZE, length - HEADER_SIZE)) {
		setMessage("file is damaged");
	} else
		loaded = loadChunks(data + HEADER_SIZE, length - HEADER_SIZE, get16(data + 6));
	free(data);
	return loaded;
}

bool SaveState::loadChunks(const unsigned char *data, unsigned int length, unsigned int machineId)
{
	SaveState *machine = findMachine();
	SaveState *ss;
	unsigned int pos;
	bool machineFound = false, cpuFound = false;

	if (!machine || machine->getMachineId() != machineId) {
		setMessage(machineId == MACHINE_264 ? "this is for the Plus/4" :
			machineId == MACHINE_C64 ? "this is for the C64" :
			machineId == MACHINE_VIC20 ? "this is for the VIC20" : "this is for another machine");
		return false;
	}
	// look at everything before touching the running machine
	for (pos = 0; pos < length; ) {
		const unsigned char *chunk = data + pos;
		if (length - pos < CHUNK_HEADER_SIZE || get32(chunk + 8) > length - pos - CHUNK_HEADER_SIZE) {
			setMessage("file is damaged");
			return false;
		}
		if (get16(chunk + 4) <= CHUNK_VERSION && !get16(chunk + 6)) {
			if (!memcmp(chunk, machine->getChunkId(0), 4))
				machineFound = true;
			else if (!memcmp(chunk, "CPU ", 4))
				cpuFound = true;
		}
		pos += CHUNK_HEADER_SIZE + get32(chunk + 8);
	}
	if (!machineFound || !cpuFound) {
		setMessage("file is not complete");
		return false;
	}

	for (ss = SaveState::getRoot(); ss; ss = ss->getNext())
		ss->prepareState();
	for (pos = 0; pos < length; ) {
		const unsigned char *chunk = data + pos;
		const unsigned int chunkLength = get32(chunk + 8);
		unsigned int n = 0;

		// reading a chunk may add or remove components (e.g. a memory expansion)
		ss = findChunk(chunk, get16(chunk + 6), n);
		if (ss && get16(chunk + 4) <= CHUNK_VERSION) {
			StateStream s(chunk + CHUNK_HEADER_SIZE, chunkLength);
			ss->syncState(n, s);
		} else {
			fprintf(stderr, "Snapshot: chunk %.4s (unit %u) skipped.\n", (const char *) chunk, get16(chunk + 6));
			if (!memcmp(chunk, "D41 ", 4))
				setMessage("drive not restored, no 1541 attached");
		}
		pos += CHUNK_HEADER_SIZE + chunkLength;
	}
	for (ss = SaveState::getRoot(); ss; ss = ss->getNext())
		ss->stateLoaded();
	return true;
}

//--------------------------------------------------------------
// YSS0 files: only the id of a chunk is known, not its length
//--------------------------------------------------------------

bool SaveState::loadOldSnapshot(const char *fname, const unsigned char *data, unsigned int length)
{
	SaveState *machine = findMachine();
	unsigned int pos;

	// the header does not tell which machine it is for
	for (pos = 4; machine && pos + 4 <= length; pos += 4) {
		if (!memcmp(data + pos, machine->getId(), 4))
			break;
	}
	if (!machine || pos + 4 > length) {
		setMessage("this is for another machine");
		return false;
	}
	ssfp = fopen(fname, "rb");
	if (!ssfp)
		return false;
	fseek(ssfp, 4, SEEK_SET);
	do {
		char id[8];
		// read chunk header & find it
		// keep reading if not found (should be 4-byte aligned)
		size_t r = fread(id, 1, 4, ssfp);
		if (r == 4) {
			SaveState* ss = findId(id);
			if (ss) {
				fprintf(stderr, "Snapshot chunk %.*s found.\n", 4, id);
				ss->readState();
			}
		}
	} while (!feof(ssfp));
	fclose(ssfp);
	ssfp = NULL;
	return true;
}

size_t SaveState::readVar(void *p, size_t size)
{
	if (ssfp) {
		size_t r = fread(p, 1, size, ssfp);
		// padding to 4-byte boundary so that chunk ID's always found
		r = ((r + 3) & ~3);
		// dummy input
		while (size++ < r)
			fgetc(ssfp);
		return size;
	}
	return 0;
}
