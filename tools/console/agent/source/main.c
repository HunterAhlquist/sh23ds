// The boot agent: a small program that takes the place of /boot.3dsx, which Luma3DS starts for the
// Homebrew Launcher, when another .3dsx ends, and at power-on with its autoboot setting. It keeps the
// console test link open (port/source/devlink.h), so tools/console/console.py always finds something
// to talk to, and opens the usual launcher on START.
//
// console.py sends it to the Homebrew Launcher's netloader once, with the arguments "install" and the
// key; it then copies itself to /boot.3dsx and keeps the launcher as /boot_launcher.3dsx.
#include <3ds.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "devlink.h"

#define BOOT     "sdmc:/boot.3dsx"
#define LAUNCHER "sdmc:/boot_launcher.3dsx"

// How an agent's file is told from the launcher's.
static const volatile char s_mark[] = "sh23ds boot agent, tools/console/agent";

typedef struct { u8* data; size_t size; } File;

static bool load(const char* path, File* f)
{
	FILE* in = fopen(path, "rb");
	f->data = NULL;
	f->size = 0;
	if (!in)
		return false;
	fseek(in, 0, SEEK_END);
	long n = ftell(in);
	fseek(in, 0, SEEK_SET);
	if (n > 0 && (f->data = malloc((size_t)n)) && fread(f->data, 1, (size_t)n, in) == (size_t)n)
		f->size = (size_t)n;
	fclose(in);
	if (!f->size) {
		free(f->data);
		f->data = NULL;
	}
	return f->size != 0;
}

static bool is_3dsx(const File* f) { return f->size > 0x20 && !memcmp(f->data, "3DSX", 4); }

static bool is_agent(const File* f)
{
	char mark[sizeof s_mark];
	size_t n = sizeof mark - 1;
	for (size_t i = 0; i < sizeof mark; i++)
		mark[i] = s_mark[i];
	for (size_t i = 0; i + n <= f->size; i++)
		if (f->data[i] == (u8)mark[0] && !memcmp(f->data + i, mark, n))
			return true;
	return false;
}

// Writes the file next to its place, reads it back, and only then replaces the old one.
static bool store(const char* path, const File* f)
{
	char part[128];
	snprintf(part, sizeof part, "%s.part", path);
	FILE* out = fopen(part, "wb");
	if (!out)
		return false;
	bool ok = fwrite(f->data, 1, f->size, out) == f->size;
	ok = fclose(out) == 0 && ok;
	File back;
	ok = ok && load(part, &back);
	if (ok) {
		ok = back.size == f->size && !memcmp(back.data, f->data, f->size);
		free(back.data);
	}
	if (!ok) {
		remove(part);
		return false;
	}
	remove(path);
	return rename(part, path) == 0;
}

static void self_path(char* out, size_t size, const char* arg)
{
	if (!strncmp(arg, "3dslink:/", 9))
		snprintf(out, size, "sdmc:/3ds/%s", arg + 9);
	else
		snprintf(out, size, "%s", arg);
}

static const char* install(const char* arg0, const char* key)
{
	char path[256];
	File me, old;
	if (key && strlen(key) == 64) {
		mkdir("sdmc:/3ds", 0777);
		mkdir("sdmc:" DEVLINK_DATA, 0777);
		File k = { (u8*)key, 64 };
		if (!store("sdmc:" DEVLINK_KEY, &k))
			return "could not write the key";
	}
	self_path(path, sizeof path, arg0);
	if (!load(path, &me))
		return "could not read this program's file";
	if (!is_3dsx(&me) || !is_agent(&me)) {
		free(me.data);
		return "this program's file is not the agent";
	}
	const char* result = "installed";
	if (load(BOOT, &old)) {
		if (!is_agent(&old) && !store(LAUNCHER, &old))
			result = "could not keep the launcher: nothing changed";
		free(old.data);
	}
	if (!strcmp(result, "installed") && !store(BOOT, &me))
		result = "could not write /boot.3dsx";
	free(me.data);
	return result;
}

// Puts the Homebrew Launcher back as /boot.3dsx.
static const char* uninstall(void)
{
	File f;
	if (!load(LAUNCHER, &f))
		return "no /boot_launcher.3dsx to put back";
	const char* result = is_3dsx(&f) && !is_agent(&f) && store(BOOT, &f) ? "the launcher is /boot.3dsx again"
	                                                                    : "could not put the launcher back";
	free(f.data);
	return result;
}

int main(int argc, char** argv)
{
	gfxInitDefault();
	PrintConsole top;
	consoleInit(GFX_TOP, &top);
	const char* result = NULL;
	if (argc > 1 && !strcmp(argv[1], "install"))
		result = install(argv[0], argc > 2 ? argv[2] : NULL);
	else if (argc > 1 && !strcmp(argv[1], "uninstall"))
		result = uninstall();
	devlink_start("agent");
	if (result)
		devlink_log(result);             // console.py reads it back

	const char* note = "";
	u32 frame = 0, together = 0;
	while (aptMainLoop()) {
		hidScanInput();
		u32 down = hidKeysDown(), held = hidKeysHeld();
		if (down & KEY_START && !(held & KEY_SELECT)) {
			struct stat st;
			if (stat(LAUNCHER, &st) != 0)
				note = "There is no /boot_launcher.3dsx.";
			else if (!devlink_run("/boot_launcher.3dsx", NULL))
				note = "Luma's loader (hb:ldr) does not answer.";
		}
		together = (held & (KEY_SELECT | KEY_X)) == (KEY_SELECT | KEY_X) ? together + 1 : 0;
		if (together == 180)
			note = uninstall();
		if (frame++ % 30 == 0) {
			printf("\x1b[2;2Hsh23ds boot agent\x1b[K");
			printf("\x1b[4;2H%s\x1b[K", devlink_status());
			printf("\x1b[6;2H%s%s\x1b[K", result ? "Install: " : "", result ? result : "");
			printf("\x1b[10;2HWaiting for tools/console/console.py.\x1b[K");
			printf("\x1b[12;2HSTART           the Homebrew Launcher");
			printf("\x1b[13;2HSELECT+X (3 s)  remove the agent");
			printf("\x1b[16;2H%s\x1b[K", note);
		}
		gfxFlushBuffers();
		gfxSwapBuffers();
		gspWaitForVBlank();
	}
	gfxExit();
	return 0;
}
