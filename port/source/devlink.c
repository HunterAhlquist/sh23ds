// The console test link (devlink.h). The protocol, one client at a time:
//
//   console   SHLINK 1 <nonce, 32 hex digits>
//   client    auth <HMAC-SHA256 of the nonce's text with the key, 64 hex digits>
//   console   ok <role>
//
// then one command a line, each answered by "ok ..." or "err <reason>". Paths come last on the line.
//
//   info                          role, a new id each start, uptime, main loop count, memory, battery
//   log <offset>                  ok <bytes> <next offset>, then that much of the log
//   ls <dir>                      "f <size> <path>" for each file in it, then ok <count>
//   tree <dir>                    the same for every file below it
//   sum <path>                    ok <size> <mtime> <crc32>
//   get <offset> <path>           ok <bytes>, then the bytes from offset to the end
//   put <size> <crc32> <path>     ok, then the client sends the bytes; ok <mtime> once they are in place
//   del <path>                    a file
//   mv|cp <from> TAB <to>
//   pak <size> <pack>/pak/<name>.lst   writes <name>.pak of that size from the pack's loose files that the list
//                                 names, as tools/sh2conv/pak.py does: ok <files>. Much quicker than sending it
//   run <path> [TAB arg ...]      leave and start another program
//   exit                          leave to the boot program (the agent)
//   fault <crash|thread|break|freeze>   fails on purpose, to check the recovery: a bad write in the main
//                                 thread or in another one, svcBreak, a main loop that stands
//   reboot
//
// Files are read and written below /3ds only, and read below /luma/dumps (Luma's own crash dumps).
// The key keeps other devices on the network out; the data itself is not encrypted.
#ifdef SH23DS_DEVLINK
#include "devlink.h"
#include <arpa/inet.h>
#include <errno.h>
#include <malloc.h>
#include <netinet/in.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define SOC_SIZE   0x40000       // the socket service's memory
#define BUF_SIZE   0x20000       // file data in one go
#define LOG_SIZE   0x10000
#define LINE_MAX_  1024
#define STALL_MS   30000         // a main loop that stands this long is frozen ("stall=<s>" in argv changes it)
#define LEAVE_MS   20000         // ... and this long when it was told to leave
#define IDLE_MS    60000         // a client that says nothing is dropped

extern int __system_argc;
extern char** __system_argv;
extern u32 __ctru_heap_size, __ctru_linear_heap_size;

static struct {
	const char* role;
	u64 t0;
	u32 id;                          // another one each start, so console.py can tell a restart
	volatile u32 beat;               // aptMainLoop calls: every loop of the game goes through it
	volatile bool leave, stop, paused;
	u32 stall_ms;
	Thread server, rescue;
	Handle ev_rescue, ev_reset, reset_thread;
	volatile u32 reset_ms;
	void (*report)(char*, size_t);
	aptHookCookie hook;
	FS_Archive sd;
	u32* soc;
	u8* buf;
	u8 key[32];
	char status[96];
	char target[256];                // the program to start on the way out
	u32 argv[0x400 / 4];
	bool has_target;
} D;

static u32 now_ms(void) { return (u32)(svcGetSystemTick() / (SYSCLOCK_ARM11 / 1000)); }

// ---------------------------------------------------------------- SHA-256, HMAC, CRC-32

typedef struct { u32 h[8]; u8 b[64]; u32 n; u64 len; } Sha;

static void sha_block(Sha* s, const u8* p)
{
	static const u32 K[64] = {
		0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
		0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
		0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
		0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
		0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
		0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
		0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
		0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
	};
#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
	u32 w[64], v[8];
	for (int i = 0; i < 16; i++)
		w[i] = (u32)p[i * 4] << 24 | (u32)p[i * 4 + 1] << 16 | (u32)p[i * 4 + 2] << 8 | p[i * 4 + 3];
	for (int i = 16; i < 64; i++) {
		u32 a = w[i - 15], b = w[i - 2];
		w[i] = w[i - 16] + w[i - 7] + (ROR(a, 7) ^ ROR(a, 18) ^ (a >> 3)) + (ROR(b, 17) ^ ROR(b, 19) ^ (b >> 10));
	}
	memcpy(v, s->h, sizeof v);
	for (int i = 0; i < 64; i++) {
		u32 e = v[4], a = v[0];
		u32 t1 = v[7] + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & v[5]) ^ (~e & v[6])) + K[i] + w[i];
		u32 t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & v[1]) ^ (a & v[2]) ^ (v[1] & v[2]));
		memmove(v + 1, v, 7 * sizeof v[0]);
		v[4] += t1;
		v[0] = t1 + t2;
	}
	for (int i = 0; i < 8; i++)
		s->h[i] += v[i];
#undef ROR
}

static void sha_init(Sha* s)
{
	static const u32 H[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
	memcpy(s->h, H, sizeof H);
	s->n = 0;
	s->len = 0;
}

static void sha_add(Sha* s, const void* data, u32 n)
{
	const u8* p = data;
	s->len += n;
	while (n--) {
		s->b[s->n++] = *p++;
		if (s->n == 64) {
			sha_block(s, s->b);
			s->n = 0;
		}
	}
}

static void sha_end(Sha* s, u8 out[32])
{
	u64 bits = s->len * 8;
	u8 one = 0x80, zero = 0, len[8];
	sha_add(s, &one, 1);
	while (s->n != 56)
		sha_add(s, &zero, 1);
	for (int i = 0; i < 8; i++)
		len[i] = (u8)(bits >> (56 - 8 * i));
	sha_add(s, len, 8);
	for (int i = 0; i < 32; i++)
		out[i] = (u8)(s->h[i / 4] >> (24 - 8 * (i % 4)));
}

static void hmac(const u8 key[32], const void* msg, u32 n, u8 out[32])
{
	u8 pad[64];
	Sha s;
	for (int i = 0; i < 64; i++)
		pad[i] = (u8)((i < 32 ? key[i] : 0) ^ 0x36);
	sha_init(&s);
	sha_add(&s, pad, 64);
	sha_add(&s, msg, n);
	sha_end(&s, out);
	for (int i = 0; i < 64; i++)
		pad[i] ^= 0x36 ^ 0x5c;
	sha_init(&s);
	sha_add(&s, pad, 64);
	sha_add(&s, out, 32);
	sha_end(&s, out);
}

static u32 crc32_add(u32 crc, const u8* p, u32 n)     // zlib's: start with 0
{
	static u32 table[256];
	if (!table[1])
		for (u32 i = 0; i < 256; i++) {
			u32 c = i;
			for (int k = 0; k < 8; k++)
				c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
			table[i] = c;
		}
	crc = ~crc;
	while (n--)
		crc = table[(crc ^ *p++) & 0xff] ^ (crc >> 8);
	return ~crc;
}

static void hex(char* out, const u8* p, int n)
{
	for (int i = 0; i < n; i++)
		sprintf(out + i * 2, "%02x", p[i]);
}

static bool unhex(u8* out, const char* s, int n)
{
	for (int i = 0; i < n * 2; i++) {
		char c = s[i];
		int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
		if (v < 0)
			return false;
		out[i / 2] = (u8)(i & 1 ? out[i / 2] | v : v << 4);
	}
	return true;
}

// ---------------------------------------------------------------- the log

static struct { char text[LOG_SIZE]; u32 end; LightLock lock; } L;   // end counts every byte ever logged

void devlink_beat(void) { D.beat++; }

void devlink_log(const char* line)
{
	if (!D.role)
		return;
	LightLock_Lock(&L.lock);
	for (const char* p = line; *p; p++)
		L.text[L.end++ % LOG_SIZE] = *p;
	L.text[L.end++ % LOG_SIZE] = '\n';
	LightLock_Unlock(&L.lock);
}

// ---------------------------------------------------------------- restarting

// The kernel resets the hardware (svcKernelSetState 7), as Luma's error screen does. Not
// APT_HardwareResetAsync, which Luma's power menu uses: NS then leaves the next start a note of what
// to open, and Luma's homebrew autoboot stands back when there is one (configureHomebrewAutoboot in
// its arm9/source/deliver_arg.c), so the console ended at the HOME Menu instead of in the agent.
// The thread is for the way out, where nothing else watches: it calls nothing but the kernel and has
// its own stack, so it works whatever state the process is in, also while the process closes.
static u8 s_reset_stack[0x400] __attribute__((aligned(8)));

static void reset_thread(void* arg)
{
	(void)arg;
	svcWaitSynchronization(D.ev_reset, U64_MAX);
	svcSleepThread((s64)D.reset_ms * 1000 * 1000);
	svcKernelSetState(7);
	svcExitThread();
}

static void __attribute__((noreturn)) reboot_now(void)
{
	// the reset does not wait for the SD card: a write another thread has begun gets a second to end
	svcSleepThread(1000 * 1000 * 1000LL);
	svcKernelSetState(7);
	APT_HardwareResetAsync();            // only if the kernel would not
	for (;;)
		svcSleepThread(1000 * 1000 * 1000LL);
}

// ---------------------------------------------------------------- crashes and freezes

void __real_svcBreak(UserBreakType type);
bool __real_aptMainLoop(void);

static volatile int s_fault;             // 1 an exception, 2 svcBreak
static volatile int s_try;               // the "fault" command, for the main thread: 'c', 'b' or 'f'
static u32 s_break_type, s_break_from, s_break_sp;
static ERRF_ExceptionData s_exc;
static u8 s_exc_stack[0x1000] __attribute__((aligned(8)));

static void __attribute__((noreturn)) fault(int kind)
{
	if (!s_fault)
		s_fault = kind;
	svcSignalEvent(D.ev_rescue);         // the rescue thread writes the file and restarts
	for (;;)
		svcSleepThread(1000 * 1000 * 1000LL);
}

static void on_exception(ERRF_ExceptionInfo* info, CpuRegisters* regs)
{
	(void)info; (void)regs;              // both are in s_exc
	fault(1);
}

// Linked in place of svcBreak (--wrap): Luma stops the console on it with a screen that waits for a
// button, before any handler of the program's own is asked.
void __wrap_svcBreak(UserBreakType type)
{
	if (!D.rescue)
		__real_svcBreak(type);
	s_break_type = type;
	s_break_from = (u32)__builtin_return_address(0);
	s_break_sp = (u32)__builtin_frame_address(0);
	fault(2);
}

static void __attribute__((noinline)) bad_write(void)
{
	volatile u32* volatile nowhere = (u32*)4;
	*nowhere = 0;
}

// Linked in place of aptMainLoop (--wrap): every loop of the game (play, menus, movies, the no-data
// page) asks it once a frame, so it shows whether the game runs, and it ends whichever loop is on.
bool __wrap_aptMainLoop(void)
{
	D.beat++;
	if (s_try == 'c')
		bad_write();
	if (s_try == 'b')
		svcBreak(USERBREAK_PANIC);
	while (s_try == 'f')
		svcSleepThread(100 * 1000 * 1000LL);
	bool go = __real_aptMainLoop();
	return go && !D.leave;
}

static void on_apt(APT_HookType type, void* arg)
{
	(void)arg;
	if (type == APTHOOK_ONSUSPEND || type == APTHOOK_ONSLEEP)
		D.paused = true;                 // the HOME Menu or sleep holds the loop: not a freeze
	else if (type == APTHOOK_ONRESTORE || type == APTHOOK_ONWAKEUP)
		D.paused = false;
}

static char s_crash[0x2000];
static u32 s_crash_n;

static void crash_add(const char* fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(s_crash + s_crash_n, sizeof s_crash - s_crash_n, fmt, ap);
	va_end(ap);
	if (n > 0)
		s_crash_n = s_crash_n + (u32)n < sizeof s_crash ? s_crash_n + (u32)n : sizeof s_crash - 1;
}

// Words on the stack that point into the code: the callers, among leftovers of earlier calls.
static void crash_stack(u32 sp)
{
	MemInfo code, stack;
	PageInfo page;
	if (R_FAILED(svcQueryMemory(&code, &page, (u32)devlink_start)) ||
	    R_FAILED(svcQueryMemory(&stack, &page, sp)) || !(stack.perm & MEMPERM_READ))
		return;
	u32 end = stack.base_addr + stack.size, n = 0;
	crash_add("stack");
	for (u32 a = sp & ~3u; a + 4 <= end && a < sp + 0x2000 && n < 48; a += 4) {
		u32 v = *(u32*)a;
		if (v >= code.base_addr && v < code.base_addr + code.size) {
			crash_add(" %08lx", (unsigned long)v);
			n++;
		}
	}
	crash_add("\n");
}

static void crash_write(const char* what, u32 stood_ms)
{
	s_crash_n = 0;
	crash_add("%s in the %s after %lu s\n", what, D.role, (unsigned long)((now_ms() - (u32)D.t0) / 1000));
	crash_add("anchor devlink_start %08lx\n", (unsigned long)devlink_start);   // where the program was loaded
	if (s_fault == 1) {
		static const char* const kinds[] = { "prefetch abort", "data abort", "undefined instruction", "vfp" };
		const CpuRegisters* r = &s_exc.regs;
		crash_add("type %s fsr %08lx far %08lx\n", (u32)s_exc.excep.type < 4 ? kinds[s_exc.excep.type] : "?",
		          (unsigned long)s_exc.excep.fsr, (unsigned long)s_exc.excep.far);
		crash_add("pc %08lx\nlr %08lx\nsp %08lx\ncpsr %08lx\n", (unsigned long)r->pc, (unsigned long)r->lr,
		          (unsigned long)r->sp, (unsigned long)r->cpsr);
		for (int i = 0; i < 13; i++)
			crash_add("r%d %08lx%s", i, (unsigned long)r->r[i], i == 12 ? "\n" : " ");
		crash_stack(r->sp);
	} else if (s_fault == 2) {
		crash_add("type svcBreak %lu\npc %08lx\n", (unsigned long)s_break_type, (unsigned long)s_break_from);
		crash_stack(s_break_sp);
	} else {
		crash_add("the main loop stood for %lu ms\n", (unsigned long)stood_ms);
	}
	if (D.report && s_crash_n < sizeof s_crash - 1) {
		D.report(s_crash + s_crash_n, sizeof s_crash - s_crash_n);
		s_crash_n += strlen(s_crash + s_crash_n);
	}
	// straight through FS: the crash may hold stdio's or malloc's lock
	Handle f;
	u32 done;
	if (R_FAILED(FSUSER_OpenFileDirectly(&f, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""),
	                                     fsMakePath(PATH_ASCII, DEVLINK_DATA "/crash.txt"),
	                                     FS_OPEN_CREATE | FS_OPEN_WRITE, 0)))
		return;
	FSFILE_SetSize(f, s_crash_n);
	FSFILE_Write(f, &done, 0, s_crash, s_crash_n, FS_WRITE_FLUSH);
	FSFILE_Close(f);
}

static void rescue_thread(void* arg)
{
	(void)arg;
	u32 seen = D.beat, since = now_ms();
	bool leaving = false;
	for (;;) {
		svcWaitSynchronization(D.ev_rescue, 500 * 1000 * 1000LL);
		if (D.stop && !s_fault)
			return;
		u32 now = now_ms();
		const char* what = s_fault ? "crash" : NULL;
		if (!what) {
			bool moved = !D.leave && (D.paused || D.beat != seen);
			if (moved || D.leave != leaving) {
				seen = D.beat;
				since = now;
				leaving = D.leave;
				continue;
			}
			if (now - since < (leaving ? LEAVE_MS : D.stall_ms))
				continue;
			what = leaving ? "freeze on the way out" : "freeze";
		}
		crash_write(what, now - since);
		// an agent that fails right after it starts would restart the console for ever
		if (!strcmp(D.role, "agent") && now - (u32)D.t0 < 60000)
			return;
		reboot_now();
	}
}

// ---------------------------------------------------------------- the connection

typedef struct { int fd, listener; bool known; u32 at, n; char in[4096]; } Conn;
static Conn C;

// Waits for the client. A console does not always hear that one has gone (a killed console.py left it
// deaf for minutes), so a silent client is dropped once another waits at the door.
static bool wait_fd(short events)
{
	u32 t = now_ms();
	while (!D.stop && !D.leave) {
		struct pollfd p[2] = { { C.fd, events, 0 }, { C.listener, POLLIN, 0 } };
		if (poll(p, 2, 250) < 0)
			return false;
		if (p[0].revents)
			return (p[0].revents & events) != 0;
		u32 silent = now_ms() - t;
		if (silent >= (C.known ? IDLE_MS : 5000) || (p[1].revents && silent >= (C.known ? 5000 : 1000)))
			return false;
		if (p[1].revents)
			svcSleepThread(50 * 1000 * 1000LL);
	}
	return false;
}

static bool would_block(int r) { return r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK); }

static bool fill(void)
{
	int r;
	do {
		if (!wait_fd(POLLIN))
			return false;
		r = recv(C.fd, C.in, sizeof C.in, 0);
	} while (would_block(r));
	if (r <= 0)
		return false;
	C.at = 0;
	C.n = (u32)r;
	return true;
}

static bool read_line(char* out, u32 size)
{
	u32 n = 0;
	for (;;) {
		if (C.at == C.n && !fill())
			return false;
		char c = C.in[C.at++];
		if (c == '\n')
			break;
		if (n + 1 >= size)
			return false;
		out[n++] = c;
	}
	out[n] = 0;
	return true;
}

static bool read_bytes(u8* out, u32 n)
{
	while (n) {
		if (C.at < C.n) {
			u32 k = C.n - C.at < n ? C.n - C.at : n;
			memcpy(out, C.in + C.at, k);
			C.at += k;
			out += k;
			n -= k;
			continue;
		}
		if (!wait_fd(POLLIN))
			return false;
		int r = recv(C.fd, out, n, 0);
		if (would_block(r))
			continue;
		if (r <= 0)
			return false;
		out += r;
		n -= (u32)r;
	}
	return true;
}

static bool send_bytes(const void* data, u32 n)
{
	const u8* p = data;
	while (n) {
		if (!wait_fd(POLLOUT))
			return false;
		int r = send(C.fd, p, n > 0x8000 ? 0x8000 : n, 0);
		if (would_block(r))
			continue;
		if (r <= 0)
			return false;
		p += r;
		n -= (u32)r;
	}
	return true;
}

static bool sayf(const char* fmt, ...)
{
	char line[LINE_MAX_];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(line, sizeof line - 1, fmt, ap);
	va_end(ap);
	if (n < 0)
		return false;
	if (n > (int)sizeof line - 2)
		n = sizeof line - 2;
	line[n++] = '\n';
	return send_bytes(line, (u32)n);
}

// ---------------------------------------------------------------- files

static bool path_ok(const char* p, bool writing)
{
	if (strstr(p, "..") || strstr(p, "//") || strlen(p) > 230)
		return false;
	for (const char* c = p; *c; c++)
		if ((u8)*c < 0x20 || (u8)*c > 0x7e || strchr("\\:*?\"<>|", *c))
			return false;
	if (!strncmp(p, "/3ds/", 5) && p[5])
		return true;
	return !writing && !strncmp(p, "/luma/dumps", 11);
}

// 0 for a file without a time stamp, which FS counts as the start of 2000 (Azahar has none at all).
static u64 mtime_of(const char* path)
{
	char full[264];
	u64 t = 0;
	snprintf(full, sizeof full, "sdmc:%s", path);
	return R_SUCCEEDED(archive_getmtime(full, &t)) && t > 946684800 ? t : 0;
}

static FS_Path fsp(const char* path) { return fsMakePath(PATH_ASCII, path); }

static bool exists(const char* path)
{
	Handle f;
	if (R_FAILED(FSUSER_OpenFile(&f, D.sd, fsp(path), FS_OPEN_READ, 0)))
		return false;
	FSFILE_Close(f);
	return true;
}

static void make_parents(const char* path)
{
	char dir[256];
	snprintf(dir, sizeof dir, "%s", path);
	for (char* c = dir + 1; *c; c++)
		if (*c == '/') {
			*c = 0;
			FSUSER_CreateDirectory(D.sd, fsp(dir), 0);
			*c = '/';
		}
}

// The new file takes the old one's place only when it is whole.
static Result replace(const char* part, const char* path)
{
	if (exists(path)) {
		Result r = FSUSER_DeleteFile(D.sd, fsp(path));
		if (R_FAILED(r))
			return r;
	}
	return FSUSER_RenameFile(D.sd, fsp(part), D.sd, fsp(path));
}

static bool cmd_put(char* arg)
{
	unsigned long size, crc;
	int at = 0;
	if (sscanf(arg, "%lu %lx %n", &size, &crc, &at) < 2 || !at || !path_ok(arg + at, true))
		return sayf("err bad put");
	const char* path = arg + at;
	char part[256];
	snprintf(part, sizeof part, "%s.part", path);
	make_parents(path);
	if (exists(part))
		FSUSER_DeleteFile(D.sd, fsp(part));
	Handle f;
	Result r = FSUSER_OpenFile(&f, D.sd, fsp(part), FS_OPEN_CREATE | FS_OPEN_WRITE, 0);
	if (R_FAILED(r))
		return sayf("err cannot create it (%08lx)", (unsigned long)r);
	if (R_FAILED(r = FSFILE_SetSize(f, size))) {
		FSFILE_Close(f);
		FSUSER_DeleteFile(D.sd, fsp(part));
		return sayf("err no room for it (%08lx)", (unsigned long)r);
	}
	bool alive = sayf("ok");
	u32 sum = 0, off = 0;
	while (alive && off < size) {
		u32 n = size - off < BUF_SIZE ? size - off : BUF_SIZE, done = 0;
		if (!(alive = read_bytes(D.buf, n)))
			break;
		sum = crc32_add(sum, D.buf, n);
		if (R_SUCCEEDED(r))              // after a failed write the rest is read and dropped
			r = FSFILE_Write(f, &done, off, D.buf, n, 0);
		if (R_SUCCEEDED(r) && done != n)
			r = -1;
		off += n;
	}
	FSFILE_Flush(f);
	FSFILE_Close(f);
	if (alive && R_SUCCEEDED(r) && sum == (u32)crc && R_SUCCEEDED(r = replace(part, path)))
		return sayf("ok %llu", (unsigned long long)mtime_of(path));
	FSUSER_DeleteFile(D.sd, fsp(part));
	return alive && (R_FAILED(r) ? sayf("err write failed (%08lx)", (unsigned long)r) : sayf("err wrong checksum"));
}

static bool open_read(const char* path, Handle* f, u64* size)
{
	if (R_FAILED(FSUSER_OpenFile(f, D.sd, fsp(path), FS_OPEN_READ, 0)))
		return false;
	if (R_SUCCEEDED(FSFILE_GetSize(*f, size)))
		return true;
	FSFILE_Close(*f);
	return false;
}

static bool cmd_get(char* arg)
{
	unsigned long off;
	int at = 0;
	Handle f;
	u64 size;
	if (sscanf(arg, "%lu %n", &off, &at) < 1 || !at || !path_ok(arg + at, false))
		return sayf("err bad get");
	if (!open_read(arg + at, &f, &size))
		return sayf("err cannot open it");
	u32 left = off < size ? (u32)size - off : 0;
	bool alive = sayf("ok %lu", (unsigned long)left);
	while (alive && left) {
		u32 n = left < BUF_SIZE ? left : BUF_SIZE, done = 0;
		if (R_FAILED(FSFILE_Read(f, &done, off, D.buf, n)) || !done) {
			alive = false;               // the client waits for bytes that will not come: hang up
			break;
		}
		alive = send_bytes(D.buf, done);
		off += done;
		left -= done;
	}
	FSFILE_Close(f);
	return alive;
}

static bool cmd_sum(const char* path, bool stamp)      // the time stamp takes 33 ms to look up
{
	Handle f;
	u64 size;
	if (!path_ok(path, false))
		return sayf("err bad path");
	if (!open_read(path, &f, &size))
		return sayf("err cannot open it");
	u32 sum = 0, done = 0;
	u64 off = 0;
	while (off < size && !D.stop && !D.leave && R_SUCCEEDED(FSFILE_Read(f, &done, off, D.buf, BUF_SIZE)) && done) {
		sum = crc32_add(sum, D.buf, done);
		off += done;
	}
	FSFILE_Close(f);
	if (off != size)
		return sayf("err cannot read it");
	return sayf("ok %llu %llu %08lx", (unsigned long long)size, (unsigned long long)(stamp ? mtime_of(path) : 0), (unsigned long)sum);
}

// The lines gather in D.buf and go out together: a packet each made 6400 files take 28 s.
static bool list_send(u32* used)
{
	u32 n = *used;
	*used = 0;
	return !n || send_bytes(D.buf, n);
}

static bool tree(const char* dir, bool deep, u32* count, u32* used)
{
	enum { N = 16 };
	Handle h;
	if (R_FAILED(FSUSER_OpenDirectory(&h, D.sd, fsp(dir))))
		return true;
	FS_DirectoryEntry* e = malloc(N * sizeof *e);
	bool alive = e != NULL;
	u32 got = 0;
	while (alive && R_SUCCEEDED(FSDIR_Read(h, &got, N, e)) && got)
		for (u32 i = 0; i < got && alive; i++) {
			char name[128], path[256];
			ssize_t n = utf16_to_utf8((u8*)name, e[i].name, sizeof name - 1);
			if (n <= 0 || n >= (ssize_t)sizeof name)
				continue;
			name[n] = 0;
			if (snprintf(path, sizeof path, "%s/%s", dir, name) >= (int)sizeof path || !path_ok(path, false))
				continue;
			if (e[i].attributes & FS_ATTRIBUTE_DIRECTORY) {
				alive = !deep || tree(path, deep, count, used);
			} else {
				// without the time stamp, which takes 33 ms a file to look up
				*used += (u32)snprintf((char*)D.buf + *used, LINE_MAX_, "f %llu %s\n",
				                       (unsigned long long)e[i].fileSize, path);
				alive = *used + LINE_MAX_ < 0x8000 || list_send(used);
				(*count)++;
			}
		}
	free(e);
	FSDIR_Close(h);
	return alive;
}

static bool cmd_cp(const char* from, const char* to)
{
	Handle a, b;
	u64 size;
	char part[256];
	if (!open_read(from, &a, &size))
		return sayf("err cannot open it");
	snprintf(part, sizeof part, "%s.part", to);
	make_parents(to);
	Result r = FSUSER_OpenFile(&b, D.sd, fsp(part), FS_OPEN_CREATE | FS_OPEN_WRITE, 0);
	if (R_SUCCEEDED(r)) {
		r = FSFILE_SetSize(b, size);
		u32 n = 0, w = 0;
		for (u64 off = 0; off < size && R_SUCCEEDED(r); off += n) {
			r = FSFILE_Read(a, &n, off, D.buf, BUF_SIZE);
			if (R_SUCCEEDED(r))
				r = n ? FSFILE_Write(b, &w, off, D.buf, n, 0) : -1;
		}
		FSFILE_Flush(b);
		FSFILE_Close(b);
		if (R_SUCCEEDED(r))
			r = replace(part, to);
	}
	FSFILE_Close(a);
	return R_SUCCEEDED(r) ? sayf("ok") : sayf("err copy failed (%08lx)", (unsigned long)r);
}

// ---------------------------------------------------------------- starting another program

// Luma's loader takes the next .3dsx to run and its argv from its "hb:ldr" port, as the Homebrew
// Launcher tells it; the program then asks APT to start its own title again on the way out.
static Result hbldr(u32 command, const void* data, u32 size, u32 buffer)
{
	Handle h;
	Result r = svcConnectToPort(&h, "hb:ldr");
	if (R_FAILED(r))
		return r;
	u32* cmd = getThreadCommandBuffer();
	cmd[0] = IPC_MakeHeader(command, 0, 2);
	cmd[1] = IPC_Desc_StaticBuffer(size, buffer);
	cmd[2] = (u32)data;
	r = svcSendSyncRequest(h);
	if (R_SUCCEEDED(r))
		r = (Result)cmd[1];
	svcCloseHandle(h);
	return r;
}

static bool set_target(const char* path, const char* args)
{
	Handle h;
	if (R_FAILED(svcConnectToPort(&h, "hb:ldr")))
		return false;
	svcCloseHandle(h);
	D.has_target = path != NULL;
	if (path) {
		char* out = (char*)&D.argv[1];
		char* end = (char*)D.argv + sizeof D.argv;
		snprintf(D.target, sizeof D.target, "%s", path);
		memset(D.argv, 0, sizeof D.argv);
		out += snprintf(out, (size_t)(end - out), "sdmc:%s", path) + 1;
		D.argv[0] = 1;
		while (args && *args) {
			u32 n = strcspn(args, "\t");
			if (out + n + 1 > end)
				break;
			memcpy(out, args, n);
			out += n + 1;
			D.argv[0]++;
			args += n + (args[n] == '\t');
		}
	}
	return true;
}

bool devlink_run(const char* path, const char* args)
{
	if (!set_target(path, args))
		return false;
	D.leave = true;
	return true;
}

// ---------------------------------------------------------------- commands

static bool cmd_info(void)
{
	u8 battery = 0, charging = 0;
	bool n3ds = false;
	PTMU_GetBatteryLevel(&battery);
	PTMU_GetBatteryChargeState(&charging);
	APT_CheckNew3DS(&n3ds);
	return sayf("ok role=%s id=%08lx up=%lu beat=%lu paused=%d new3ds=%d heap=%lu linear=%lu battery=%d charging=%d log=%lu",
	            D.role, (unsigned long)D.id, (unsigned long)((now_ms() - (u32)D.t0) / 1000), (unsigned long)D.beat, D.paused, n3ds,
	            (unsigned long)(__ctru_heap_size >> 10), (unsigned long)(__ctru_linear_heap_size >> 10), battery,
	            charging, (unsigned long)L.end);
}

static bool cmd_log(const char* arg)
{
	u32 from = strtoul(arg, NULL, 10), n = 0;
	LightLock_Lock(&L.lock);
	u32 end = L.end;
	if (from > end)
		from = 0;
	if (end - from > LOG_SIZE)
		from = end - LOG_SIZE;           // the older part is gone
	for (u32 i = from; i != end; i++)
		D.buf[n++] = (u8)L.text[i % LOG_SIZE];
	LightLock_Unlock(&L.lock);
	return sayf("ok %lu %lu", (unsigned long)n, (unsigned long)end) && send_bytes(D.buf, n);
}

typedef struct { u64 hash; u32 ofs, size; } PakEntry;     // pak.c

static int by_hash(const void* a, const void* b)
{
	u64 x = ((const PakEntry*)a)->hash, y = ((const PakEntry*)b)->hash;
	return x < y ? -1 : x > y;
}

// The named files into out, 512-aligned; false with a reason in why
static bool pak_files(Handle out, char* names, const char* root, PakEntry* e, u32 max, u32* n, u32* at, char why[96])
{
	for (char* p = strtok(names, "\n"); p; p = strtok(NULL, "\n"), (*n)++) {
		char path[512];
		Handle f;
		u64 size = 0;
		u32 got = 0, put;
		snprintf(path, sizeof path, "%s/%.200s", root, p);
		if (*n >= max || !open_read(path, &f, &size)) {
			snprintf(why, 96, "no %.80s", p);
			return false;
		}
		e[*n] = (PakEntry){ 0xcbf29ce484222325ull, *at, (u32)size };
		for (const char* c = p; *c; c++)
			e[*n].hash = (e[*n].hash ^ (u8)(*c >= 'A' && *c <= 'Z' ? *c + 32 : *c)) * 0x100000001b3ull;
		for (u32 off = 0, piece; off < size; off += got, *at += piece) {
			bool ok = R_SUCCEEDED(FSFILE_Read(f, &got, off, D.buf, BUF_SIZE)) && got;
			piece = (got + 511) & ~511u;     // the last one with the zeros up to the next file
			if (ok)
				memset(D.buf + got, 0, piece - got);
			if (!ok || R_FAILED(FSFILE_Write(out, &put, *at, D.buf, piece, 0)) || put != piece) {
				FSFILE_Close(f);
				snprintf(why, 96, "copying %.80s", p);
				return false;
			}
		}
		FSFILE_Close(f);
	}
	return true;
}

static bool cmd_pak(char* arg)
{
	unsigned long total;
	int skip = 0;
	char root[240], part[256], path[248], why[96] = "";
	if (sscanf(arg, "%lu %n", &total, &skip) < 1 || !skip || !path_ok(arg + skip, true))
		return sayf("err bad pak");
	snprintf(root, sizeof root, "%s", arg + skip);
	char* dir = strstr(root, "/pak/");
	char* dot = strrchr(arg + skip, '.');
	if (!dir || !dot || strcmp(dot, ".lst"))
		return sayf("err bad pak");
	*dir = 0;
	snprintf(path, sizeof path, "%.*s.pak", (int)(dot - (arg + skip)), arg + skip);
	snprintf(part, sizeof part, "%s.part", path);
	Handle f = 0, out = 0;
	u64 size = 0;
	u32 got = 0, n = 0, at = 0, max = 0, put = 0;
	if (!open_read(arg + skip, &f, &size) || size > 0x100000)
		return sayf("err no list");
	char* names = malloc((u32)size + 1);
	bool ok = names && R_SUCCEEDED(FSFILE_Read(f, &got, 0, names, (u32)size)) && got == size;
	FSFILE_Close(f);
	if (ok) {
		names[size] = 0;
		for (u32 i = 0; i < size; i++)
			max += names[i] == '\n';
	}
	PakEntry* e = ok ? malloc(max * sizeof *e + 16) : NULL;
	FSUSER_DeleteFile(D.sd, fsp(part));
	ok = e && R_SUCCEEDED(FSUSER_OpenFile(&out, D.sd, fsp(part), FS_OPEN_CREATE | FS_OPEN_WRITE, 0));
	if (ok && R_FAILED(FSFILE_SetSize(out, total))) {
		snprintf(why, sizeof why, "no room");
		ok = false;
	}
	ok = ok && pak_files(out, names, root, e, max, &n, &at, why);
	if (ok) {
		u32 index = at, foot[4] = { 0x4b503353, 1, n, index };
		qsort(e, n, sizeof *e, by_hash);
		memcpy(e + n, foot, sizeof foot);
		u32 bytes = n * sizeof *e + sizeof foot;
		ok = index + bytes == total && R_SUCCEEDED(FSFILE_Write(out, &put, index, e, bytes, FS_WRITE_FLUSH)) && put == bytes;
		if (!ok)
			snprintf(why, sizeof why, "it would have %lu bytes", (unsigned long)(index + bytes));
	}
	free(names);
	free(e);
	if (out)
		FSFILE_Close(out);
	ok = ok && R_SUCCEEDED(replace(part, path));
	if (!ok)
		FSUSER_DeleteFile(D.sd, fsp(part));
	return ok ? sayf("ok %lu", (unsigned long)n) : sayf("err %s", why[0] ? why : "failed");
}

// One command; false hangs up.
static bool command(char* line)
{
	char* arg = strchr(line, ' ');
	if (arg)
		*arg++ = 0;
	else
		arg = line + strlen(line);
	if (!strcmp(line, "info")) return cmd_info();
	if (!strcmp(line, "log")) return cmd_log(arg);
	if (!strcmp(line, "put")) return cmd_put(arg);
	if (!strcmp(line, "get")) return cmd_get(arg);
	if (!strcmp(line, "pak")) return cmd_pak(arg);
	if (!strcmp(line, "sum")) return cmd_sum(arg, true);
	if (!strcmp(line, "crc")) return cmd_sum(arg, false);
	if (!strcmp(line, "tree") || !strcmp(line, "ls")) {
		u32 count = 0, used = 0;
		if (!path_ok(arg, false))
			return sayf("err bad path");
		return tree(arg, line[0] == 't', &count, &used) && list_send(&used) && sayf("ok %lu", (unsigned long)count);
	}
	if (!strcmp(line, "del")) {
		if (!path_ok(arg, true))
			return sayf("err bad path");
		return R_SUCCEEDED(FSUSER_DeleteFile(D.sd, fsp(arg))) ? sayf("ok") : sayf("err cannot delete it");
	}
	if (!strcmp(line, "mv") || !strcmp(line, "cp")) {
		char* to = strchr(arg, '\t');
		if (to)
			*to++ = 0;
		if (!to || !path_ok(arg, true) || !path_ok(to, true))
			return sayf("err bad path");
		if (line[0] == 'c')
			return cmd_cp(arg, to);
		if (!exists(arg))
			return sayf("err cannot open it");
		make_parents(to);
		return R_SUCCEEDED(replace(arg, to)) ? sayf("ok") : sayf("err cannot move it");
	}
	if (!strcmp(line, "run")) {
		char* args = strchr(arg, '\t');
		if (args)
			*args++ = 0;
		if (!path_ok(arg, true) || !exists(arg))
			return sayf("err no such program");
		if (!set_target(arg, args))
			return sayf("err no hb:ldr (Luma3DS starts .3dsx files)");
		sayf("ok");                      // answered first: leaving ends the connection
		D.leave = true;
		return false;
	}
	if (!strcmp(line, "exit")) {
		D.has_target = false;
		sayf("ok");
		D.leave = true;
		return false;
	}
	if (!strcmp(line, "fault")) {
		if (!strchr("ctbf", *arg) || !*arg)
			return sayf("err which fault?");
		sayf("ok");
		if (*arg == 't')
			bad_write();
		s_try = *arg;
		return true;
	}
	if (!strcmp(line, "reboot")) {
		sayf("ok");
		close(C.fd);
		C.fd = -1;
		svcSleepThread(300 * 1000 * 1000LL);
		reboot_now();
	}
	return sayf("err unknown command");
}

static void serve(void)
{
	static u32 count;
	u8 seed[48], digest[32], theirs[32];
	char nonce[33], line[LINE_MAX_];
	u64 tick = svcGetSystemTick();
	memcpy(seed, D.key, 32);
	memcpy(seed + 32, &tick, 8);
	count++;
	memcpy(seed + 40, &count, 4);
	memcpy(seed + 44, (const void*)&D.beat, 4);
	Sha s;
	sha_init(&s);
	sha_add(&s, seed, sizeof seed);
	sha_end(&s, digest);
	hex(nonce, digest, 16);
	C.at = C.n = 0;
	if (!sayf("SHLINK 1 %s", nonce) || !read_line(line, sizeof line))
		return;
	hmac(D.key, nonce, 32, digest);
	u8 diff = 1;
	if (!strncmp(line, "auth ", 5) && strlen(line) == 69 && unhex(theirs, line + 5, 32)) {
		diff = 0;
		for (int i = 0; i < 32; i++)
			diff |= theirs[i] ^ digest[i];
	}
	if (diff) {
		svcSleepThread(1000 * 1000 * 1000LL);
		sayf("err wrong key");
		return;
	}
	C.known = true;
	if (!sayf("ok %s", D.role))
		return;
	while (!D.stop && !D.leave && read_line(line, sizeof line))
		if (!command(line))
			break;
}

static bool load_key(void)
{
	Handle f;
	u64 size;
	u32 got = 0;
	char text[64];
	if (!open_read(DEVLINK_KEY, &f, &size))
		return false;
	Result r = FSFILE_Read(f, &got, 0, text, sizeof text);
	FSFILE_Close(f);
	return R_SUCCEEDED(r) && got == sizeof text && unhex(D.key, text, 32);
}

static bool wifi_up(void)
{
	u32 status = 0;
	return R_SUCCEEDED(ACU_GetStatus(&status)) && status == 3;
}

// Started by Luma's autoboot there may be nothing else that asks for the Wi-Fi.
static void wifi_connect(void)
{
	acuConfig conf;
	Handle ev;
	memset(&conf, 0, sizeof conf);
	if (R_FAILED(ACU_CreateDefaultConfig(&conf)) || R_FAILED(svcCreateEvent(&ev, RESET_ONESHOT)))
		return;
	ACU_SetNetworkArea(&conf, 2);
	ACU_SetAllowApType(&conf, 7);        // any of the three connections in the System Settings
	ACU_SetRequestEulaVersion(&conf);
	if (R_SUCCEEDED(ACU_ConnectAsync(&conf, ev)))
		for (int i = 0; i < 60 && !D.stop && !D.leave; i++)
			if (svcWaitSynchronization(ev, 250 * 1000 * 1000LL) == 0)
				break;
	svcCloseHandle(ev);
}

static void server_thread(void* arg)
{
	(void)arg;
	while (!D.stop && !D.leave && !load_key()) {
		snprintf(D.status, sizeof D.status, "no key: run console.py install");
		svcSleepThread(500 * 1000 * 1000LL);
	}
	for (int tries = 0; !D.stop && !D.leave; tries++) {
		if (!wifi_up()) {
			snprintf(D.status, sizeof D.status, "waiting for the Wi-Fi");
			if (tries >= 3)
				wifi_connect();
		}
		bool soc = R_SUCCEEDED(socInit(D.soc, SOC_SIZE));
		int fd = soc ? socket(AF_INET, SOCK_STREAM, 0) : -1;
		int on = 1;                      // the last program's connections may still hold the port
		if (fd >= 0)
			setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
		struct sockaddr_in a = { 0 };
		a.sin_family = AF_INET;
		a.sin_port = htons(DEVLINK_PORT);
		a.sin_addr.s_addr = htonl(INADDR_ANY);
		if (fd >= 0 && bind(fd, (struct sockaddr*)&a, sizeof a) == 0 && listen(fd, 2) == 0) {
			struct in_addr me = { (u32)gethostid() };
			snprintf(D.status, sizeof D.status, "listening on %s", inet_ntoa(me));
			while (!D.stop && !D.leave) {
				struct pollfd p = { fd, POLLIN, 0 };
				int r = poll(&p, 1, 500);
				if (r < 0 || (r > 0 && !(p.revents & POLLIN)))
					break;                 // the Wi-Fi went: open it all again
				if (!r)
					continue;
				C.fd = accept(fd, NULL, NULL);
				if (C.fd < 0)
					break;
				C.listener = fd;
				C.known = false;
				fcntl(C.fd, F_SETFL, fcntl(C.fd, F_GETFL, 0) | O_NONBLOCK);
				serve();
				if (C.fd >= 0)
					close(C.fd);
				C.fd = -1;
			}
		}
		if (fd >= 0)
			close(fd);
		if (soc)
			socExit();
		for (int i = 0; i < 4 && !D.stop && !D.leave; i++)
			svcSleepThread(250 * 1000 * 1000LL);
	}
}

const char* devlink_status(void) { return D.status; }
void devlink_set_report(void (*fn)(char* out, size_t size)) { D.report = fn; }

// At exit(), before libctru closes APT: the threads end, and the next program is named to the loader.
static void devlink_stop(void)
{
	D.stop = true;
	threadJoin(D.server, U64_MAX);
	if (D.has_target) {
		if (R_SUCCEEDED(hbldr(2, D.target, strlen(D.target) + 1, 0)))
			hbldr(3, D.argv, sizeof D.argv, 1);
	}
	if (D.leave)
		aptSetChainloaderToSelf();       // with no target named, Luma starts /boot.3dsx
	D.reset_ms = LEAVE_MS;               // from here on only this thread watches the way out
	svcSignalEvent(D.ev_reset);
	svcSignalEvent(D.ev_rescue);
	threadJoin(D.rescue, U64_MAX);
}

void devlink_start(const char* role)
{
	if (D.role)
		return;
	D.t0 = now_ms();
	D.id = (u32)svcGetSystemTick() * 2654435761u ^ (u32)osGetTime();
	D.stall_ms = STALL_MS;
	for (int i = 1; i < __system_argc; i++)
		if (!strncmp(__system_argv[i], "stall=", 6) && atoi(__system_argv[i] + 6) > 0)
			D.stall_ms = (u32)atoi(__system_argv[i] + 6) * 1000;
	LightLock_Init(&L.lock);
	C.fd = -1;
	D.soc = memalign(0x1000, SOC_SIZE);
	D.buf = malloc(BUF_SIZE);
	if (!D.soc || !D.buf || R_FAILED(FSUSER_OpenArchive(&D.sd, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""))))
		return;
	acInit();
	ptmuInit();
	svcCreateEvent(&D.ev_rescue, RESET_ONESHOT);
	svcCreateEvent(&D.ev_reset, RESET_ONESHOT);
	aptHook(&D.hook, on_apt, NULL);
	aptSetSleepAllowed(false);           // closing the lid does not end a test
	s32 prio = 0x30;
	svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
	D.role = role;
	// above the main thread, so a main thread that spins does not keep them out
	svcCreateThread(&D.reset_thread, reset_thread, 0, (u32*)(s_reset_stack + sizeof s_reset_stack), prio - 3, -2);
	D.rescue = threadCreate(rescue_thread, NULL, 16 * 1024, prio - 2, -2, false);
	D.server = threadCreate(server_thread, NULL, 32 * 1024, prio - 1, -2, false);
	if (D.rescue)
		threadOnException(on_exception, s_exc_stack + sizeof s_exc_stack, &s_exc);
	atexit(devlink_stop);
}
#endif
