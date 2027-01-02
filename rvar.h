#ifndef _RVAR_H
#define _RVAR_H

#include "types.h"

// Access to the settings (rvar_t) by resource name, independent of the menu.
// Toggle, int, hex and flip list settings point to an int sized variable.
class Rvar {
public:
	// Case-insensitive lookup of a resource name in all settings groups
	static rvar_t *find(const char *name);
	// Settings that can be given a value from text (toggle, int, hex, flip list)
	static bool isSettable(const rvar_t *rv);
	// Converts text to a value for the setting. text is NULL for a bare switch,
	// which is only valid for toggles and means "on".
	static bool parse(const rvar_t *rv, const char *text, int &result);
	// Stores the value and calls the setting's apply hook. If the hook rejects
	// the value, the previous one is put back and false is returned.
	static bool store(rvar_t *rv, int value);
	static int get(const rvar_t *rv) { return *(const int *) rv->value; }
	// Writes the variable without applying it
	static void put(rvar_t *rv, int value) { *(int *) rv->value = value; }
	// Current value as text for display, flip lists with their label
	static void format(const rvar_t *rv, char *buf, unsigned int len);
	// Current value as text that parse() reads back (toggles as 0/1)
	static void formatValue(const rvar_t *rv, char *buf, unsigned int len);
	static int compareNoCase(const char *a, const char *b);
};

// Values for several settings, applied together: the machine type first,
// because switching machines recreates the emulated hardware and the machine
// specific settings (REU, NTSC etc.) with it, then the rest in the order they
// were added. When a setting is given more than once, the last value counts.
class RvarBatch {
public:
	enum {
		MAX_ENTRIES = 64
	};

	// messagePrefix starts each message; reportAdjusted also reports values
	// that the machine changed (e.g. NTSC on a PAL only machine)
	RvarBatch(const char *messagePrefix, bool reportAdjusted);
	virtual ~RvarBatch() {}
	// text is what the value came from, for messages
	bool add(rvar_t *rv, int value, const char *text);
	// Returns false if a value was rejected; that setting keeps its previous value
	bool apply();

protected:
	// Called for each value applied
	virtual void applied(rvar_t *rv, int original, int value) {}

private:
	struct Entry {
		rvar_t *rv;
		int value;
		char text[64];
	};

	bool overriddenLater(unsigned int index) const;

	Entry entries[MAX_ENTRIES];
	unsigned int nrOfEntries;
	const char *prefix;
	bool reportAdjusted;
};

// Command line handling.
//   -Name=value   any setting by its resource name (case-insensitive), see -help
//   -Name         a toggle switched on
//   -c64 etc.     shortcuts for common settings
//   --            everything after it is a file name
// Anything else is a file name. Options may also start with "--".
// Parsing has no side effects: values are checked for syntax right away and
// applied later, once the config file has been read.
class CommandLine : public RvarBatch {
public:
	enum {
		MAX_FILES = 2
	};

	CommandLine();
	// Reports problems on stderr and returns false if there were any
	bool parse(int argc, char *argv[]);
	bool wantsHelp() const { return help; }
	bool skipConfig() const { return noConfig; }
	unsigned int fileCount() const { return nrOfFiles; }
	const char *file(unsigned int i) const { return i < nrOfFiles ? files[i] : NULL; }
	// apply() sets the values given (see RvarBatch)
	// Puts back the values the settings had before apply(), except those that
	// have been changed again since (e.g. in the menu). Used before saving the
	// config file, so that the command line does not change it.
	void restoreOverrides();
	void printHelp(const char *exeName) const;

protected:
	virtual void applied(rvar_t *rv, int original, int value);

private:
	struct Override {
		rvar_t *rv;
		int original;
		int applied;
	};

	bool addSetting(const char *arg, const char *name, const char *valueText);

	Override overrides[MAX_ENTRIES];
	unsigned int nrOfOverrides;
	const char *files[MAX_FILES];
	unsigned int nrOfFiles;
	bool help;
	bool noConfig;
};

#endif // _RVAR_H
