/* rdp-greeter: gives a user who has no desktop session one, then sends the RDP client to it.
 *
 * usage: rdp-greeter SOCKET_FD ETC_DIR STATE_DIR        (started by rdp-gate)
 *        rdp-greeter SOCKET_FD ETC_DIR STATE_DIR CREDENTIALS_FD CLIENT_ADDRESS
 *                                (started by rdp-credssp, for a client that has logged in with NLA)
 *
 * Accepts the RDP connection over TLS, takes the user name and password that the client sends, and
 * signs in with them to the Mac's own Screen Sharing service on 127.0.0.1 (VNC, security type 30).
 * screensharingd then has macOS create a session off the physical screen. launchd starts the
 * user's RDP server in it; when that listens, the client gets a Server Redirection with a routing
 * token that rdp-gate recognises, and connects again by itself.
 *
 * The password is held in this process only, which ends with the connection. It is not logged.
 */
#include "common.h"

#include <CommonCrypto/CommonCrypto.h>
#include <CoreText/CoreText.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/pwr_mgt/IOPMLib.h>
#include <OpenDirectory/OpenDirectory.h>
#include <notify.h>
#include <pthread.h>
#include <stdatomic.h>

#include <openssl/bn.h>

#include <freerdp/codec/interleaved.h>
#include <freerdp/codec/planar.h>
#include <freerdp/constants.h>
#include <freerdp/crypto/certificate.h>
#include <freerdp/crypto/privatekey.h>
#include <freerdp/error.h>
#include <freerdp/freerdp.h>
#include <freerdp/peer.h>
#include <freerdp/redirection.h>
#include <freerdp/update.h>
#include <winpr/ssl.h>
#include <winpr/string.h>
#include <winpr/synch.h>
#include <winpr/winsock.h>

#define FIELD 64          /* bytes for each of name and password in security type 30 */
#define ACTIVATE_S 60     /* a client has this long to get through the RDP connection sequence */
#define SESSION_S 90      /* for the desktop; screensharingd itself waits 45 */
#define SERVER_S 40       /* for the user's RDP server after that */
#define FIRST_LOGIN_S 150 /* and longer: at an account's first login launchd holds it back for a minute */
#define MESSAGE_S 30      /* how long an error stays on the screen */
#define REDIRECT_S 20     /* for the client to leave after the redirect */
/* Domains lock an account after some wrong passwords, often 5, and forget them only when none came
 * for a while, often 5 minutes. The user's own server allows 2 as well (mac_shadow.c has the same rule and why). */
#define ATTEMPTS 2
#define QUIET_S 1260
#define QUIET_NLA_S 330
#define LOCK_S 100        /* to wait for another greeter that is creating the same session */
#define ACCOUNT_S 25      /* for the domain to answer */
#define DISPLAY_S 15      /* for the display to wake */
#define BOX_W 1600
#define BOX_H 400
#define TILE 64

enum
{
	WORKING,
	READY,
	FAILED
};

static const char *g_etc, *g_state;
static char g_from[64], g_domain[256], g_user[256], g_password[256];
static bool g_nla;
static gate_user g_target;
static _Atomic(const char*) g_text;
static atomic_int g_result;
static atomic_bool g_client_gone;

static void step(const char* text)
{
	atomic_store(&g_text, text);
	/* not what was typed: people type passwords into the name field */
	say("%s: %s: %s", g_from, g_target.name[0] ? g_target.name : "unlisted user", text);
}

static void fail(const char* text)
{
	step(text);
	atomic_store(&g_result, FAILED);
}

/* ---- the Mac's sessions ---- */

typedef struct
{
	bool exists, done, console;
} session;

static session find_session(uid_t uid)
{
	session s = { 0 };
	const io_registry_entry_t root = IORegistryGetRootEntry(kIOMainPortDefault);
	CFArrayRef all =
	    IORegistryEntryCreateCFProperty(root, CFSTR("IOConsoleUsers"), kCFAllocatorDefault, 0);
	IOObjectRelease(root);
	if (!all)
		return s;
	for (CFIndex i = 0; i < CFArrayGetCount(all); i++)
	{
		CFDictionaryRef d = CFArrayGetValueAtIndex(all, i);
		CFNumberRef n = CFDictionaryGetValue(d, CFSTR("kCGSSessionUserIDKey"));
		int64_t id = -1;
		if (!n || !CFNumberGetValue(n, kCFNumberSInt64Type, &id) || (uid_t)id != uid)
			continue;
		s.exists = true;
		s.done = CFDictionaryGetValue(d, CFSTR("kCGSessionLoginDoneKey")) == kCFBooleanTrue;
		s.console = CFDictionaryGetValue(d, CFSTR("kCGSSessionOnConsoleKey")) == kCFBooleanTrue;
	}
	CFRelease(all);
	return s;
}

/* Whether the Mac's own screen shows somebody's session (it can be locked), not the login window */
static bool console_in_use(void)
{
	bool found = false;
	const io_registry_entry_t root = IORegistryGetRootEntry(kIOMainPortDefault);
	CFArrayRef all =
	    IORegistryEntryCreateCFProperty(root, CFSTR("IOConsoleUsers"), kCFAllocatorDefault, 0);
	IOObjectRelease(root);
	if (!all)
		return false;
	for (CFIndex i = 0; i < CFArrayGetCount(all); i++)
	{
		CFDictionaryRef d = CFArrayGetValueAtIndex(all, i);
		if (CFDictionaryGetValue(d, CFSTR("kCGSSessionOnConsoleKey")) == kCFBooleanTrue &&
		    CFDictionaryGetValue(d, CFSTR("kCGSessionLoginDoneKey")) == kCFBooleanTrue)
			found = true;
	}
	CFRelease(all);
	return found;
}

/* ---- signing in to Screen Sharing ---- */

static bool get(int fd, void* to, size_t n)
{
	for (unsigned char* p = to; n > 0;)
	{
		const ssize_t got = recv(fd, p, n, 0);
		if (got <= 0)
			return false;
		p += got;
		n -= (size_t)got;
	}
	return true;
}

static bool put(int fd, const void* from, size_t n)
{
	return send(fd, from, n, 0) == (ssize_t)n;
}

static bool dh_login(int fd, const char* user, const char* password)
{
	unsigned char head[4], *buf = NULL, plain[2 * FIELD], cipher[2 * FIELD];
	unsigned char key[CC_MD5_DIGEST_LENGTH];
	bool ok = false;
	size_t moved = 0;
	if (strlen(user) >= FIELD || strlen(password) >= FIELD || !get(fd, head, 4))
		return false;
	const int g = head[0] << 8 | head[1], size = head[2] << 8 | head[3];
	if (size < 64 || size > 1024 || !(buf = calloc(4, (size_t)size)))
		return false;
	unsigned char *mod = buf, *theirs = buf + size, *shared = buf + 2 * size, *mine = buf + 3 * size;
	BN_CTX* ctx = BN_CTX_new();
	BIGNUM *p = NULL, *y = NULL, *x = BN_secure_new(), *r = BN_secure_new(), *gen = BN_new();
	if (!ctx || !x || !r || !gen || !get(fd, mod, (size_t)size) || !get(fd, theirs, (size_t)size))
		goto out;
	p = BN_bin2bn(mod, size, NULL);
	y = BN_bin2bn(theirs, size, NULL);
	if (!p || !y || !BN_is_odd(p) || BN_num_bits(p) < 512 || BN_is_zero(y) || BN_is_one(y) || BN_cmp(y, p) >= 0)
		goto out;
	if (!BN_set_word(gen, (BN_ULONG)g) || !BN_priv_rand_range(x, p) ||
	    !BN_mod_exp_mont_consttime(r, y, x, p, ctx, NULL) || BN_bn2binpad(r, shared, size) != size ||
	    !BN_mod_exp_mont_consttime(r, gen, x, p, ctx, NULL) || BN_bn2binpad(r, mine, size) != size)
		goto out;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
	CC_MD5(shared, (CC_LONG)size, key); /* the protocol says MD5 */
#pragma clang diagnostic pop
	arc4random_buf(plain, sizeof(plain));
	strlcpy((char*)plain, user, FIELD);
	strlcpy((char*)plain + FIELD, password, FIELD);
	if (CCCrypt(kCCEncrypt, kCCAlgorithmAES, kCCOptionECBMode, key, sizeof(key), NULL, plain,
	            sizeof(plain), cipher, sizeof(cipher), &moved) != kCCSuccess ||
	    moved != sizeof(cipher))
		goto out;
	ok = put(fd, cipher, sizeof(cipher)) && put(fd, mine, (size_t)size);
out:
	memset_s(plain, sizeof(plain), 0, sizeof(plain));
	memset_s(key, sizeof(key), 0, sizeof(key));
	memset_s(shared, (size_t)size, 0, (size_t)size);
	BN_free(p);
	BN_free(y);
	BN_clear_free(x);
	BN_clear_free(r);
	BN_free(gen);
	BN_CTX_free(ctx);
	free(buf);
	return ok;
}

/* Returns the connected socket, -1 when Screen Sharing can't be used, -2 when it refused the login. */
static int screen_sharing_login(const char* user, const char* password)
{
	const struct timeval wait = { .tv_sec = 30 };
	const int on = 1;
	struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons(5900) };
	to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	unsigned char b[256], n = 0;
	int rc = -1;
	const int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0)
		return -1;
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait));
	setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
	if (connect(fd, (struct sockaddr*)&to, sizeof(to)) != 0 || !get(fd, b, 12) ||
	    memcmp(b, "RFB ", 4) != 0 || !put(fd, "RFB 003.008\n", 12) || !get(fd, &n, 1) || n == 0 ||
	    !get(fd, b, n) || !memchr(b, 30, n) || !put(fd, "\x1e", 1) || !dh_login(fd, user, password))
		goto out;
	if (!get(fd, b, 4))
		goto out;
	rc = -2;
	if (b[0] | b[1] | b[2] | b[3])
		goto out;
	rc = -1;
	if (put(fd, "\x01", 1)) /* ClientInit, shared: now screensharingd creates the session */
		return fd;
out:
	close(fd);
	return rc;
}

/* ---- login attempts, so that nobody can lock an account through us ---- */

/* Counts this attempt before it is made: one whose answer never comes may have failed too. False
 * when there were too many, or when it can't be counted. */
static bool may_attempt(const char* path)
{
	char line[64];
	int count = 0;
	time_t last = 0;
	const time_t now = time(NULL);
	FILE* f = fopen(path, "r");
	if (f)
	{
		while (fgets(line, sizeof(line), f))
		{
			count++;
			last = (time_t)atoll(line);
		}
		fclose(f);
	}
	if (now - last > (g_nla ? QUIET_NLA_S : QUIET_S))
		count = 0;
	if (count >= ATTEMPTS)
	{
		fail(g_nla ? "Too many login attempts. Try again in 6 minutes." : "Too many login attempts. Try again in 21 minutes.");
		return false;
	}
	f = fopen(path, count ? "a" : "w");
	const bool ok = f && fprintf(f, "%lld\n", (long long)now) > 0;
	if (!f || fclose(f) != 0 || !ok)
	{
		fail("This Mac's remote login has a problem: it can't write its state.");
		return false;
	}
	return true;
}

/* ---- the account ---- */

/* Just after the Mac wakes or its network changes, it can't reach the domain for some seconds.
 * Screen Sharing then doesn't find the account and calls that a wrong password. */
static bool account_is_known(const char* name)
{
	bool known = false;
	CFStringRef user = CFStringCreateWithCString(NULL, name, kCFStringEncodingUTF8);
	for (int i = 0; user && !known && i < ACCOUNT_S * 2; i++)
	{
		if (i)
			usleep(500000);
		ODNodeRef node = ODNodeCreateWithNodeType(NULL, kODSessionDefault, kODNodeTypeAuthentication, NULL);
		ODRecordRef rec = node ? ODNodeCopyRecord(node, kODRecordTypeUsers, user, NULL, NULL) : NULL;
		known = rec != NULL;
		if (rec)
			CFRelease(rec);
		if (node)
			CFRelease(node);
	}
	if (user)
		CFRelease(user);
	return known;
}

/* Finds the member with the domain account typed: "user", "DOMAIN\\user" or "user@domain". */
static bool find_typed(const char* typed, gate_user* u)
{
	char name[128];
	short_name(typed, name, sizeof(name));
	/* The Mac finds no domain account for some seconds after a session starts or ends. After NLA it
	 * is certain that the account exists, so wait longer. */
	const time_t end = time(NULL) + (g_nla ? 15 : 4);
	do
	{
		/* after NLA the name is the plain account name, or the login isn't for this Mac */
		if (find_user(g_nla ? typed : name, u))
			return true;
		memset(u, 0, sizeof(*u));
		usleep(500000);
	} while (time(NULL) < end && !atomic_load(&g_client_gone));
	/* not the name: people type passwords into this field */
	say("%s: no member has the name given", g_from);
	return false;
}

/* ---- the display ---- */

static bool display_is_on(void)
{
	int64_t state = 4;
	const io_service_t w =
	    IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("IODisplayWrangler"));
	if (!w)
		return true;
	CFDictionaryRef d =
	    IORegistryEntryCreateCFProperty(w, CFSTR("IOPowerManagement"), kCFAllocatorDefault, 0);
	if (d)
	{
		CFNumberRef n = CFDictionaryGetValue(d, CFSTR("CurrentPowerState"));
		if (n)
			CFNumberGetValue(n, kCFNumberSInt64Type, &state);
		CFRelease(d);
	}
	IOObjectRelease(w);
	return state >= 4;
}

/* A session that macOS creates while the display sleeps or is just waking never gets an active
 * display, even after it wakes, and nothing can be captured there (macOS 15.8.3). So wake the
 * display first, let it settle, and keep it on until the user's server runs. */
static IOPMAssertionID wake_display(void)
{
	IOPMAssertionID activity = kIOPMNullAssertionID, keep = kIOPMNullAssertionID;
	const bool was_on = display_is_on();
	IOPMAssertionCreateWithName(kIOPMAssertionTypePreventUserIdleDisplaySleep, kIOPMAssertionLevelOn,
	                            CFSTR("rdp-greeter: starting a desktop"), &keep);
	IOPMAssertionDeclareUserActivity(CFSTR("rdp-greeter: starting a desktop"), kIOPMUserActiveLocal,
	                                 &activity);
	for (int i = 0; i < DISPLAY_S * 10 && !display_is_on(); i++)
		usleep(100000);
	if (!display_is_on())
		say("%s: the display doesn't wake", g_from);
	if (!was_on)
		sleep(3);
	return keep;
}

/* ---- the work, in its own thread so that the RDP connection stays alive ---- */

/* Screen Sharing gives a desktop of its own only while somebody else's is on the Mac's screen. At the
 * login window it shows that window instead, whoever signs in, and no session ever comes. */
static bool console_checked(void)
{
	if (console_in_use())
		return true;
	say("%s: no new session: the Mac's own screen is at the login window", g_from);
	fail("This Mac can't open a new desktop now, because nobody is\n"
	     "logged in on its own screen.\n"
	     "Someone has to log in at the Mac first. They can lock the\n"
	     "screen afterwards. Then connect again.");
	return false;
}

static bool create_session(void)
{
	unsigned char drop[65536];
	char path[1024];
	snprintf(path, sizeof(path), "%s/attempts-%s%u", g_state, g_nla ? "nla-" : "", g_target.uid);
	if (strlen(g_password) >= FIELD)
	{
		fail("This password is too long for the Mac's Screen Sharing (63 bytes at most).");
		return false;
	}
	if (!listener_is(5900, 0))
	{
		fail("Screen Sharing on this Mac isn't answering. Is it switched on?");
		return false;
	}
	if (!console_checked())
		return false;
	step("Starting your desktop...");
	const IOPMAssertionID keep = wake_display();
	bool ok = false;
	int fd = -1;
	if (!account_is_known(g_target.name))
	{
		fail("This Mac can't reach the domain for your account just now. Try again.");
		goto out;
	}
	if (!console_checked() || !may_attempt(path)) /* again: the above can take a while */
		goto out;
	fd = screen_sharing_login(g_target.name, g_password);
	if (fd == -2)
		fail("The Mac refused this user name or password.");
	else if (fd < 0)
		fail("The Mac's Screen Sharing broke off the login. Try again.");
	if (fd < 0)
		goto out;
	unlink(path);
	/* Closing this too early could end the login, so keep it (and empty it) until the server runs. */
	fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
	const time_t end = time(NULL) + SESSION_S;
	session s = { 0 };
	while (time(NULL) < end && !(s = find_session(g_target.uid)).done)
	{
		while (recv(fd, drop, sizeof(drop), 0) > 0)
			;
		usleep(200000);
	}
	ok = s.done;
	if (!ok)
	{
		fail("The Mac didn't open a desktop in time.");
		goto out;
	}
	say("%s: %s has a session, %s the physical screen", g_from, g_target.name, s.console ? "ON" : "off");
	const time_t up = time(NULL) + SERVER_S;
	while (time(NULL) < up && !server_port(&g_target))
	{
		notify_post(KNOCK); /* again each time: launchd loads the job a second or so after the desktop */
		while (recv(fd, drop, sizeof(drop), 0) > 0)
			;
		usleep(300000);
	}
out:
	if (fd >= 0)
		close(fd);
	if (keep != kIOPMNullAssertionID)
		IOPMAssertionRelease(keep);
	return ok;
}

/* One login at a time for a user: two at once would both find no session and both sign in. */
static int lock_logins(void)
{
	char path[1024];
	snprintf(path, sizeof(path), "%s/login-%u.lock", g_state, g_target.uid);
	const int lock = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	for (int i = 0; lock >= 0 && i < LOCK_S * 2; i++)
	{
		if (flock(lock, LOCK_EX | LOCK_NB) == 0)
			return lock;
		if (atomic_load(&g_client_gone))
			break;
		usleep(500000);
	}
	if (lock >= 0)
		close(lock);
	return -1;
}

static void* work(void* unused)
{
	char path[1024];
	(void)unused;
	if (!find_typed(g_user, &g_target))
	{
		fail("This user isn't set up for remote desktop on this Mac.");
		return NULL;
	}
	if (!find_session(g_target.uid).exists)
	{
		const int lock = lock_logins();
		if (lock < 0)
		{
			fail("Another login for this user is under way. Try again in a minute.");
			return NULL;
		}
		const bool ok = find_session(g_target.uid).exists || create_session();
		close(lock);
		if (!ok)
			return NULL;
	}
	if (!server_port(&g_target))
		step("Preparing your desktop.\nThe first time, this takes a minute or two...");
	for (int i = 0; i < FIRST_LOGIN_S && !server_port(&g_target) && !atomic_load(&g_client_gone); i++)
	{
		notify_post(KNOCK);
		sleep(1);
	}
	if (!server_port(&g_target))
	{
		fail("Your desktop is open, but its remote desktop server isn't running.");
		return NULL;
	}
	/* The client comes back with NLA, which needs the server's Unix socket. Without it that would only
	 * lead here again, and so on: then let it come without NLA. */
	int fd = -1;
	for (int i = 0; g_nla && i < 25 && (fd = connect_server(&g_target)) < 0; i++)
		usleep(200000);
	if (fd >= 0)
		close(fd);
	else if (g_nla)
	{
		say("%s: %s's server has no socket for the gate", g_from, g_target.name);
		allow_without_nla(g_state, g_from);
	}
	/* For a client that doesn't follow the redirect: its next connection goes there too. */
	snprintf(path, sizeof(path), "%s/client-%s", g_state, g_from);
	FILE* f = fopen(path, "w");
	if (f)
	{
		fprintf(f, "%u\n", g_target.uid);
		fclose(f);
	}
	step("Connecting to your desktop...");
	atomic_store(&g_result, READY);
	return NULL;
}

/* ---- the RDP side ---- */

typedef struct
{
	rdpContext context;
	bool active, started;
	const char* shown;
} greeter;

static bool draw_text(greeter* g, const char* text)
{
	static uint8_t px[BOX_W * BOX_H * 4];
	rdpContext* ctx = &g->context;
	rdpSettings* st = ctx->settings;
	const UINT32 dw = freerdp_settings_get_uint32(st, FreeRDP_DesktopWidth);
	const UINT32 dh = freerdp_settings_get_uint32(st, FreeRDP_DesktopHeight);
	const UINT32 depth = freerdp_settings_get_uint32(st, FreeRDP_ColorDepth);
	const UINT32 bw = MIN(BOX_W, dw & ~3u), bh = MIN(BOX_H, dh & ~3u);
	const UINT32 left = ((dw - bw) / 2) & ~3u, top = ((dh - bh) / 2) & ~3u;
	bool ok = true;

	memset(px, 0, sizeof(px));
	CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
	CGContextRef cg = CGBitmapContextCreate(px, bw, bh, 8, BOX_W * 4, cs,
	                                        kCGBitmapByteOrder32Little | kCGImageAlphaNoneSkipFirst);
	const CGFloat white[4] = { 1, 1, 1, 1 };
	CGColorRef color = CGColorCreate(cs, white);
	CTFontRef font = CTFontCreateWithName(CFSTR("Helvetica"), dw > 2000 ? 40 : 24, NULL);
	char copy[1024], *next = copy;
	int lines = 1, at = 0;
	snprintf(copy, sizeof(copy), "%s", text);
	for (const char* p = copy; *p; p++)
		lines += *p == '\n';
	const double step_y = dw > 2000 ? 54 : 34;
	for (const char* one; cg && color && font && (one = strsep(&next, "\n")); at++)
	{
		CFStringRef str = CFStringCreateWithCString(NULL, one, kCFStringEncodingUTF8);
		if (!str)
			continue;
		const void* k[] = { kCTFontAttributeName, kCTForegroundColorAttributeName };
		const void* v[] = { font, color };
		CFDictionaryRef attr = CFDictionaryCreate(NULL, k, v, 2, &kCFTypeDictionaryKeyCallBacks,
		                                          &kCFTypeDictionaryValueCallBacks);
		CFAttributedStringRef as = CFAttributedStringCreate(NULL, str, attr);
		CTLineRef line = CTLineCreateWithAttributedString(as);
		const double w = CTLineGetTypographicBounds(line, NULL, NULL, NULL);
		CGContextSetTextPosition(cg, MAX(0, (bw - w) / 2), bh / 2.0 + ((lines - 1) / 2.0 - at) * step_y - step_y / 4);
		CTLineDraw(line, cg);
		CFRelease(line);
		CFRelease(as);
		CFRelease(attr);
		CFRelease(str);
	}
	if (font)
		CFRelease(font);
	if (color)
		CGColorRelease(color);
	if (cg)
		CGContextRelease(cg);
	CGColorSpaceRelease(cs);

	BITMAP_PLANAR_CONTEXT* planar =
	    freerdp_bitmap_planar_context_new(PLANAR_FORMAT_HEADER_RLE, TILE, TILE);
	BITMAP_INTERLEAVED_CONTEXT* inter = bitmap_interleaved_context_new(TRUE);
	BYTE* out = malloc(TILE * TILE * 8);
	ok = planar && inter && out;
	for (UINT32 y = 0; ok && y < bh; y += TILE)
		for (UINT32 x = 0; ok && x < bw; x += TILE)
		{
			BITMAP_DATA b = { 0 };
			BITMAP_UPDATE up = { .number = 1, .rectangles = &b };
			UINT32 size = TILE * TILE * 8;
			b.width = MIN(TILE, bw - x);
			b.height = MIN(TILE, bh - y);
			b.destLeft = left + x;
			b.destTop = top + y;
			b.destRight = b.destLeft + b.width - 1;
			b.destBottom = b.destTop + b.height - 1;
			b.compressed = TRUE;
			b.bitmapDataStream = out;
			if (depth < 32)
			{
				ok = interleaved_compress(inter, out, &size, b.width, b.height, px, PIXEL_FORMAT_BGRX32,
				                          BOX_W * 4, x, y, NULL, depth);
				b.bitsPerPixel = depth;
			}
			else
			{
				ok = freerdp_bitmap_compress_planar(planar, &px[(y * BOX_W + x) * 4], PIXEL_FORMAT_BGRX32,
				                                    b.width, b.height, BOX_W * 4, out, &size) != NULL;
				b.bitsPerPixel = 32;
			}
			const UINT32 bytes = (b.bitsPerPixel + 7) / 8;
			b.bitmapLength = b.cbCompMainBodySize = size;
			b.cbScanWidth = b.width * bytes;
			b.cbUncompressedSize = b.width * b.height * bytes;
			ok = ok && ctx->update->BitmapUpdate(ctx, &up);
		}
	free(out);
	if (planar)
		freerdp_bitmap_planar_context_free(planar);
	if (inter)
		bitmap_interleaved_context_free(inter);
	return ok;
}

static bool redirect(freerdp_peer* peer)
{
	char token[64];
	rdpRedirection* r = redirection_new();
	size_t chars = 0;
	UINT32 bad = 0;
	WCHAR* pw = ConvertUtf8ToWCharAlloc(g_password, &chars);
	/* FreeRDP puts "Cookie: msts=" before this and CR LF after it */
	const int len = snprintf(token, sizeof(token), "gate%u", g_target.uid);
	bool ok = r && pw;
	ok = ok && redirection_set_flags(r, LB_LOAD_BALANCE_INFO | LB_USERNAME | LB_PASSWORD |
	                                    (g_domain[0] ? LB_DOMAIN : 0)) &&
	     redirection_set_session_id(r, 0) &&
	     redirection_set_byte_option(r, LB_LOAD_BALANCE_INFO, (const BYTE*)token, (size_t)len) &&
	     redirection_set_string_option(r, LB_USERNAME, g_target.name) &&
	     (!g_domain[0] || redirection_set_string_option(r, LB_DOMAIN, g_domain)) &&
	     redirection_set_byte_option(r, LB_PASSWORD, (const BYTE*)pw, (chars + 1) * sizeof(WCHAR)) &&
	     redirection_settings_are_valid(r, &bad) && peer->SendServerRedirection(peer, r);
	if (pw)
	{
		memset_s(pw, chars * sizeof(WCHAR), 0, chars * sizeof(WCHAR));
		free(pw);
	}
	redirection_free(r);
	return ok;
}

static BOOL on_post_connect(freerdp_peer* peer)
{
	(void)peer;
	return TRUE;
}

static bool start_work(greeter* g)
{
	pthread_t t;
	g->started = true;
	if (pthread_create(&t, NULL, work, NULL) != 0)
		return false;
	pthread_detach(t);
	return true;
}

/* The domain registers the Mac under its short name and the domain of site.conf */
static const char* how_to_connect(void)
{
	static char text[512];
	char host[256] = { 0 };
	(void)gethostname(host, sizeof(host) - 1);
	host[strcspn(host, ".")] = '\0';
	snprintf(text, sizeof(text),
	         "Your user name and password didn't arrive.\nClose this window and run:\n"
	         "mstsc /v:%s." SITE_DOMAIN " /prompt\n"
	         "Windows then asks for them before it connects.",
	         host);
	return text;
}

static BOOL on_activate(freerdp_peer* peer)
{
	greeter* g = (greeter*)peer->context;
	rdpSettings* st = peer->context->settings;
	g->active = true;
	g->shown = NULL;
	alarm(0);
	if (g->started)
		return TRUE;
	const char* user = g_nla ? NULL : freerdp_settings_get_string(st, FreeRDP_Username);
	const char* password = freerdp_settings_get_string(st, FreeRDP_Password);
	if (!g_nla)
		snprintf(g_user, sizeof(g_user), "%s", user ? user : "");
	if (!g_nla && (!password || strlcpy(g_password, password, sizeof(g_password)) >= sizeof(g_password)))
		g_password[0] = '\0';
	/* Never ask for a password on this screen: only the Remote Desktop program should. */
	g->started = true;
	if (!g_user[0] || !g_password[0])
		fail(how_to_connect());
	else
		return start_work(g);
	return TRUE;
}

static bool set_up(freerdp_peer* peer)
{
	char path[1024];
	rdpSettings* st = peer->context->settings;
	snprintf(path, sizeof(path), "%s/server.key", g_etc);
	rdpPrivateKey* key = freerdp_key_new_from_file_enc(path, NULL);
	snprintf(path, sizeof(path), "%s/server.crt", g_etc);
	rdpCertificate* crt = freerdp_certificate_new_from_file(path);
	if (!key || !crt)
	{
		say("can't read server.key or server.crt");
		return false;
	}
	return freerdp_settings_set_pointer_len(st, FreeRDP_RdpServerRsaKey, key, 1) &&
	       freerdp_settings_set_pointer_len(st, FreeRDP_RdpServerCertificate, crt, 1) &&
	       freerdp_settings_set_bool(st, FreeRDP_TlsSecurity, TRUE) &&
	       freerdp_settings_set_bool(st, FreeRDP_NlaSecurity, FALSE) &&
	       freerdp_settings_set_bool(st, FreeRDP_ExtSecurity, FALSE) &&
	       freerdp_settings_set_bool(st, FreeRDP_RdpSecurity, FALSE) &&
	       freerdp_settings_set_bool(st, FreeRDP_RdstlsSecurity, FALSE) &&
	       freerdp_settings_set_bool(st, FreeRDP_SupportGraphicsPipeline, FALSE) &&
	       freerdp_settings_set_bool(st, FreeRDP_RemoteFxCodec, FALSE) &&
	       freerdp_settings_set_bool(st, FreeRDP_NSCodec, FALSE) &&
	       freerdp_settings_set_uint32(st, FreeRDP_ColorDepth, 32);
}

int main(int argc, char** argv)
{
	if (argc != 4 && argc != 6)
		return 2;
	const int fd = atoi(argv[1]);
	g_etc = argv[2];
	g_state = argv[3];
	umask(077);
	/* FreeRDP waits without limit for a client that starts TLS and says nothing more. The signal
	 * ends the process. */
	signal(SIGALRM, SIG_DFL);
	alarm(ACTIVATE_S);
	signal(SIGPIPE, SIG_IGN);
	peer_address(fd, g_from, sizeof(g_from));
	if (argc == 6)
	{
		struct
		{
			char domain[256], user[256], password[256];
		} c;
		const int cfd = atoi(argv[4]);
		if (read(cfd, &c, sizeof(c)) != (ssize_t)sizeof(c))
			return 1;
		close(cfd);
		strlcpy(g_domain, c.domain, sizeof(g_domain));
		strlcpy(g_user, c.user, sizeof(g_user));
		strlcpy(g_password, c.password, sizeof(g_password));
		memset_s(&c, sizeof(c), 0, sizeof(c));
		strlcpy(g_from, argv[5], sizeof(g_from));
		g_nla = true;
	}
	WSADATA wsa;
	winpr_InitializeSSL(WINPR_SSL_INIT_DEFAULT);
	if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
		return 1;
	freerdp_peer* peer = freerdp_peer_new(fd);
	if (!peer)
		return 1;
	peer->ContextSize = sizeof(greeter);
	peer->local = g_nla; /* the client chose NLA, this connection is TLS only: see gcc.c */
	if (!freerdp_peer_context_new(peer) || !set_up(peer))
		return 1;
	peer->PostConnect = on_post_connect;
	peer->Activate = on_activate;
	if (!peer->Initialize(peer))
		return 1;
	greeter* g = (greeter*)peer->context;
	time_t end = 0;
	bool finishing = false;
	for (;;)
	{
		HANDLE h[32];
		const DWORD n = peer->GetEventHandles(peer, h, ARRAYSIZE(h));
		if (n == 0 || WaitForMultipleObjects(n, h, FALSE, 100) == WAIT_FAILED)
			break;
		if (!peer->CheckFileDescriptor(peer))
			break;
		if (!g->active)
			continue;
		const char* text = atomic_load(&g_text);
		const int result = atomic_load(&g_result);
		if (text && text != g->shown)
		{
			if (!draw_text(g, text))
				say("%s: couldn't draw the message", g_from);
			g->shown = text;
		}
		if (result != WORKING && !finishing)
		{
			finishing = true;
			end = time(NULL) + (result == READY ? REDIRECT_S : MESSAGE_S);
			if (result == READY)
				say("%s: redirect %s", g_from, redirect(peer) ? "sent" : "FAILED");
			memset_s(g_password, sizeof(g_password), 0, sizeof(g_password));
		}
		if (finishing && time(NULL) > end)
			break;
	}
	atomic_store(&g_client_gone, true);
	say("%s: greeter done", g_from);
	if (atomic_load(&g_result) == FAILED)
	{
		/* or the client takes it for a network failure and keeps reconnecting with the same password */
		freerdp_set_error_info(peer->context->rdp, ERRINFO_SERVER_INSUFFICIENT_PRIVILEGES);
		(void)peer->Close(peer);
	}
	peer->Disconnect(peer);
	/* The work may still run if the client left early: let it finish, so that the session it asked
	 * for is ready next time. The process then ends and takes everything with it. */
	while (g->started && atomic_load(&g_result) == WORKING)
		usleep(200000);
	return 0;
}
