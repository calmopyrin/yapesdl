#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <cerrno>
#include <climits>
#include "rvar.h"

//-----------------------------------------------------------------------------
// Rvar
//-----------------------------------------------------------------------------

int Rvar::compareNoCase(const char *a, const char *b)
{
	for (;; a++, b++) {
		const int ca = tolower((unsigned char) *a);
		const int cb = tolower((unsigned char) *b);
		if (ca != cb || !ca)
			return ca - cb;
	}
}

rvar_t *Rvar::find(const char *name)
{
	if (!name || !*name)
		return NULL;
	for (rvar_t **group = settings; *group; ++group) {
		for (rvar_t *rv = *group; rv->type != RVAR_NULL; ++rv) {
			if (!compareNoCase(rv->resourceName, name))
				return rv;
		}
	}
	return NULL;
}

bool Rvar::isSettable(const rvar_t *rv)
{
	switch (rv->type) {
		case RVAR_TOGGLE:
		case RVAR_INT:
		case RVAR_HEX:
		case RVAR_STRING_FLIPLIST:
			return rv->value != NULL;
		default:
			return false;
	}
}

// Whole string must be a number; no leading blanks, no trailing characters
static bool parseLong(const char *text, int base, long &result)
{
	char *end;

	if (!*text || isspace((unsigned char) *text))
		return false;
	errno = 0;
	result = strtol(text, &end, base);
	return !errno && !*end;
}

static const char *const toggleOnWords[] = { "1", "on", "yes", "true" };
static const char *const toggleOffWords[] = { "0", "off", "no", "false" };

bool Rvar::parse(const rvar_t *rv, const char *text, int &result)
{
	long number;

	switch (rv->type) {
		case RVAR_TOGGLE:
			if (!text) {
				result = 1;
				return true;
			}
			for (unsigned int i = 0; i < sizeof(toggleOnWords) / sizeof(toggleOnWords[0]); i++) {
				if (!compareNoCase(text, toggleOnWords[i])) {
					result = 1;
					return true;
				}
				if (!compareNoCase(text, toggleOffWords[i])) {
					result = 0;
					return true;
				}
			}
			return false;

		case RVAR_INT:
			if (!text || !parseLong(text, 10, number) || number < INT_MIN || number > INT_MAX)
				return false;
			result = (int) number;
			return true;

		case RVAR_STRING_FLIPLIST:
			// index into the list
			if (!text || !parseLong(text, 10, number) || number < 0 || number > INT_MAX)
				return false;
			result = (int) number;
			return true;

		case RVAR_HEX:
			if (!text)
				return false;
			if (text[0] == '$')
				text += 1;
			else if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X'))
				text += 2;
			// a sign would be taken by strtol, it is not hex notation
			if (*text == '-' || *text == '+')
				return false;
			if (!parseLong(text, 16, number) || number < 0 || number > INT_MAX)
				return false;
			result = (int) number;
			return true;

		default:
			return false;
	}
}

bool Rvar::store(rvar_t *rv, int value)
{
	if (!isSettable(rv))
		return false;

	const int previous = get(rv);
	put(rv, value);
	if (rv->apply && !rv->apply()) {
		put(rv, previous);
		return false;
	}
	return true;
}

void Rvar::format(const rvar_t *rv, char *buf, unsigned int len)
{
	if (!len)
		return;
	if (!isSettable(rv)) {
		snprintf(buf, len, "-");
		return;
	}
	switch (rv->type) {
		case RVAR_TOGGLE:
			snprintf(buf, len, "%s", get(rv) ? "on" : "off");
			break;
		case RVAR_HEX:
			snprintf(buf, len, "$%04X", (unsigned int) get(rv));
			break;
		case RVAR_STRING_FLIPLIST:
			if (rv->label) {
				snprintf(buf, len, "%d (%s)", get(rv), rv->label());
				break;
			}
			// fall through
		default:
			snprintf(buf, len, "%d", get(rv));
			break;
	}
}

void Rvar::formatValue(const rvar_t *rv, char *buf, unsigned int len)
{
	if (!len)
		return;
	switch (rv->type) {
		case RVAR_TOGGLE:
			snprintf(buf, len, "%d", get(rv) ? 1 : 0);
			break;
		case RVAR_HEX:
			snprintf(buf, len, "%04X", (unsigned int) get(rv));
			break;
		default:
			snprintf(buf, len, "%d", get(rv));
			break;
	}
}

//-----------------------------------------------------------------------------
// RvarBatch
//-----------------------------------------------------------------------------

RvarBatch::RvarBatch(const char *messagePrefix, bool reportAdjusted_) : nrOfEntries(0),
	prefix(messagePrefix ? messagePrefix : ""), reportAdjusted(reportAdjusted_)
{
}

bool RvarBatch::add(rvar_t *rv, int value, const char *text)
{
	if (nrOfEntries >= MAX_ENTRIES) {
		fprintf(stderr, "%sToo many settings, ignoring: %s\n", prefix, text);
		return false;
	}
	Entry &e = entries[nrOfEntries++];
	e.rv = rv;
	e.value = value;
	snprintf(e.text, sizeof(e.text), "%s", text);
	return true;
}

bool RvarBatch::overriddenLater(unsigned int index) const
{
	for (unsigned int i = index + 1; i < nrOfEntries; i++) {
		if (entries[i].rv == entries[index].rv)
			return true;
	}
	return false;
}

bool RvarBatch::apply()
{
	const rvar_t *machineType = Rvar::find("EmulationLevel");
	char current[64];
	bool ok = true;

	for (unsigned int pass = 0; pass < 2; pass++) {
		for (unsigned int i = 0; i < nrOfEntries; i++) {
			const Entry &e = entries[i];
			if ((e.rv == machineType) != (pass == 0) || overriddenLater(i))
				continue;

			const int original = Rvar::get(e.rv);
			if (!Rvar::store(e.rv, e.value)) {
				fprintf(stderr, "%sValue not accepted: %s\n", prefix, e.text);
				ok = false;
				continue;
			}
			const int value = Rvar::get(e.rv);
			if (value != e.value && reportAdjusted) {
				Rvar::format(e.rv, current, sizeof(current));
				fprintf(stderr, "%s%s: not possible here, %s is %s\n", prefix, e.text, e.rv->resourceName, current);
			}
			applied(e.rv, original, value);
		}
	}
	return ok;
}

//-----------------------------------------------------------------------------
// CommandLine
//-----------------------------------------------------------------------------

struct Shortcut {
	const char *name;
	const char *setting;
	const char *value;
	const char *description;
};

static const Shortcut shortcuts[] = {
	{ "plus4", "EmulationLevel", "0", "Commodore Plus/4 (cycle exact)" },
	{ "plus4fast", "EmulationLevel", "1", "Commodore Plus/4 (fast, line based)" },
	{ "c64", "EmulationLevel", "2", "Commodore 64" },
	{ "vic20", "EmulationLevel", "3", "Commodore VIC-20" },
	{ "ntsc", "NTSCMode", "on", "NTSC video" },
	{ "pal", "NTSCMode", "off", "PAL video" },
	{ "warp", "50HzTimerActive", "off", "no speed limit" },
};

static const unsigned int nrOfShortcuts = sizeof(shortcuts) / sizeof(shortcuts[0]);

CommandLine::CommandLine() : RvarBatch(NULL, true), nrOfOverrides(0), nrOfFiles(0), help(false), noConfig(false)
{
}

bool CommandLine::parse(int argc, char *argv[])
{
	bool ok = true;
	bool optionsEnded = false;

	for (int i = 1; i < argc; i++) {
		const char *arg = argv[i];

		// file name (a lone "-" included)
		if (optionsEnded || arg[0] != '-' || !arg[1]) {
			if (nrOfFiles < MAX_FILES) {
				files[nrOfFiles++] = arg;
			} else {
				fprintf(stderr, "Too many file names: %s\n", arg);
				ok = false;
			}
			continue;
		}

		const char *name = arg + 1;
		if (*name == '-') {
			name += 1;
			if (!*name) {
				optionsEnded = true;
				continue;
			}
		}

		// split into name and value
		char key[sizeof(((rvar_t *) 0)->resourceName)];
		const char *equals = strchr(name, '=');
		const size_t keyLength = equals ? (size_t) (equals - name) : strlen(name);
		const char *valueText = equals ? equals + 1 : NULL;

		if (!keyLength || keyLength >= sizeof(key)) {
			fprintf(stderr, "Unknown option: %s\n", arg);
			ok = false;
			continue;
		}
		memcpy(key, name, keyLength);
		key[keyLength] = 0;

		const bool isHelp = !Rvar::compareNoCase(key, "help") || !Rvar::compareNoCase(key, "h")
			|| !Rvar::compareNoCase(key, "?");
		const bool isNoConf = !Rvar::compareNoCase(key, "noconf");
		const Shortcut *shortcut = NULL;
		for (unsigned int s = 0; s < nrOfShortcuts && !shortcut; s++) {
			if (!Rvar::compareNoCase(key, shortcuts[s].name))
				shortcut = &shortcuts[s];
		}

		if ((isHelp || isNoConf || shortcut) && valueText) {
			fprintf(stderr, "Option takes no value: %s\n", arg);
			ok = false;
		} else if (isHelp) {
			help = true;
		} else if (isNoConf) {
			noConfig = true;
		} else if (shortcut) {
			if (!addSetting(arg, shortcut->setting, shortcut->value))
				ok = false;
		} else if (!addSetting(arg, key, valueText)) {
			ok = false;
		}
	}
	return ok;
}

bool CommandLine::addSetting(const char *arg, const char *name, const char *valueText)
{
	rvar_t *rv = Rvar::find(name);
	int value;

	if (!rv || !Rvar::isSettable(rv)) {
		fprintf(stderr, "Unknown option: %s\n", arg);
		return false;
	}
	if (!Rvar::parse(rv, valueText, value)) {
		if (valueText)
			fprintf(stderr, "Invalid value: %s\n", arg);
		else
			fprintf(stderr, "Option needs a value: %s=...\n", arg);
		return false;
	}
	return add(rv, value, arg);
}

void CommandLine::applied(rvar_t *rv, int original, int value)
{
	for (unsigned int i = 0; i < nrOfOverrides; i++) {
		if (overrides[i].rv == rv) {
			overrides[i].applied = value;
			return;
		}
	}
	if (nrOfOverrides < MAX_ENTRIES) {
		Override &o = overrides[nrOfOverrides++];
		o.rv = rv;
		o.original = original;
		o.applied = value;
	}
}

void CommandLine::restoreOverrides()
{
	for (unsigned int i = 0; i < nrOfOverrides; i++) {
		const Override &o = overrides[i];
		if (Rvar::get(o.rv) == o.applied)
			Rvar::put(o.rv, o.original);
	}
	nrOfOverrides = 0;
}

void CommandLine::printHelp(const char *exeName) const
{
	char left[80];
	char current[64];
	const char *baseName = exeName ? exeName : "yapesdl";

	for (const char *p = baseName; *p; p++) {
		if (*p == '/' || *p == '\\')
			baseName = p + 1;
	}

	printf("\nUsage: %s [options] [file]\n\n", baseName);
	printf("  %-34s %s\n", "file", "program, tape or disk image to autostart");
	printf("  %-34s %s\n", "-help", "this list");
	printf("  %-34s %s\n", "-noconf", "do not read or write the config file");
	for (unsigned int s = 0; s < nrOfShortcuts; s++) {
		snprintf(left, sizeof(left), "-%s", shortcuts[s].name);
		printf("  %-34s %s\n", left, shortcuts[s].description);
	}
	printf("  %-34s %s\n", "--", "end of options, the rest are file names");

	printf("\nSettings, current value in brackets. Toggles can also be given as\n"
		"-Name (on); hex values as $FFFF, 0xFFFF or FFFF; lists by their index.\n\n");
	for (rvar_t **group = settings; *group; ++group) {
		for (const rvar_t *rv = *group; rv->type != RVAR_NULL; ++rv) {
			const char *hint;

			if (!Rvar::isSettable(rv))
				continue;
			switch (rv->type) {
				case RVAR_TOGGLE:
					hint = "on|off";
					break;
				case RVAR_HEX:
					hint = "hex";
					break;
				case RVAR_STRING_FLIPLIST:
					hint = "index";
					break;
				default:
					hint = "n";
					break;
			}
			snprintf(left, sizeof(left), "-%s=<%s>", rv->resourceName, hint);
			Rvar::format(rv, current, sizeof(current));
			printf("  %-34s %s [%s]\n", left, rv->menuName, current);
		}
	}
	printf("\nSettings given on the command line are not written to the config file on exit.\n");
}
