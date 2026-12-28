/* rdp-session: starts the RDP server of the user whose desktop session this is.
 *
 * usage: rdp-session          (from /Library/LaunchAgents, in every session)
 *
 * Does nothing for users who aren't in the group rdp-users. Otherwise finds a free port on
 * 127.0.0.1 and runs the server on it until the server ends.
 *
 * macOS looks up the privacy permissions (Screen Recording, Accessibility) of the program that
 * launchd started: this one, also for its child processes. So this program has them, and only ever
 * runs SERVER, from a folder that only root can change. Both are signed with the hardened runtime,
 * so nobody can load code of their own into them with DYLD_INSERT_LIBRARIES. Any user can start this
 * program with any arguments and environment, so it takes neither: OPENSSL_MODULES would load code
 * too, and the server's "-auth" would switch off its password check.
 */
#include "common.h"

#include <dispatch/dispatch.h>
#include <spawn.h>
#include <xpc/xpc.h>

#define SERVER "/usr/local/rdp-gate/bin/freerdp-shadow-cli"

static pid_t g_server;

/* What an earlier server of ours left. Only one runs at a time: launchd sees to that. */
static bool remove_old(const char* path, uid_t uid, void* arg)
{
	(void)uid, (void)arg;
	unlink(path);
	return false;
}

static void on_stop(int sig)
{
	kill(g_server, sig);
}

int main(void)
{
	gate_user u;
	char port[32], home[1100], user[80], logname[80], tmp[1100] = "TMPDIR=", logs[1100], sock[160], gate[64];
	/* The greeter's knock, which makes launchd start us at once instead of some seconds after the
	 * login. It has to be taken, or launchd would start us again after we end. */
	xpc_set_event_stream_handler("com.apple.notifyd.matching", dispatch_get_global_queue(0, 0),
	                             ^(xpc_object_t event) { (void)event; });
	if (!allowed(getpwuid(getuid()), &u))
	{
		sleep(2);
		return 0; /* launchd tries again after the next knock or login */
	}
	int found = 0;
	for (int i = 0; !found && i < PORTS; i++)
	{
		/* from a different start for each user: two logins at once seldom want the same port */
		const int p = FIRST_PORT + (int)((u.uid + (unsigned)i) % PORTS);
		struct sockaddr_in at = { .sin_family = AF_INET, .sin_port = htons((uint16_t)p) };
		at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		const int fd = socket(AF_INET, SOCK_STREAM, 0), on = 1;
		setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
		if (fd >= 0 && bind(fd, (struct sockaddr*)&at, sizeof(at)) == 0)
			found = p;
		close(fd);
	}
	if (!found)
		return 1;
	const struct passwd* pw = getpwuid(u.uid);
	if (!pw)
		return 1;
	snprintf(home, sizeof(home), "HOME=%s", pw->pw_dir);
	snprintf(user, sizeof(user), "USER=%s", u.name);
	snprintf(logname, sizeof(logname), "LOGNAME=%s", u.name);
	confstr(_CS_DARWIN_USER_TEMP_DIR, tmp + 7, sizeof(tmp) - 7);
	snprintf(logs, sizeof(logs), "WLOG_FILEAPPENDER_OUTPUT_FILE_PATH=%s/Library/Logs", pw->pw_dir);
	snprintf(port, sizeof(port), "/port:%d", found);
	const struct passwd* account = getpwnam(GATE_ACCOUNT);
	uint64_t name = 0;
	arc4random_buf(&name, sizeof(name));
	each_socket(u.uid, remove_old, NULL);
	snprintf(sock, sizeof(sock), "FREERDP_SHADOW_GATE_SOCKET=" SOCKETS "/%u-%016llx.sock", u.uid, name);
	snprintf(gate, sizeof(gate), "FREERDP_SHADOW_GATE_UID=%d", account ? (int)account->pw_uid : -1);
	char* env[] = { home, user, logname, tmp, logs,
		            "PATH=/usr/bin:/bin:/usr/sbin:/sbin", "LANG=en_US.UTF-8",
		            "WLOG_LEVEL=INFO", "WLOG_APPENDER=FILE",
		            "WLOG_FILEAPPENDER_OUTPUT_FILE_NAME=rdp-server.log",
		            "FREERDP_SHADOW_ASK_TOKEN=" ASK_TOKEN, sock, gate,
		            /* the desktop takes the size closest to the client's, but never on the Mac's own screen */
		            "FREERDP_SHADOW_MAC_RESIZE=background",
		            /* OpenSSL's built-in paths are those of the folder it was built in */
		            "OPENSSL_CONF=/dev/null", "OPENSSL_MODULES=/var/empty", NULL };
	char* args[] = { SERVER, port, "/bind-address:127.0.0.1", "/sec:tls",
		             "-gfx-avc444", "-gfx-avc420", "-gfx-rfx", "/max-connections:16", NULL };
	int status = 0;
	if (posix_spawn(&g_server, SERVER, NULL, NULL, args, env) != 0)
		return 1;
	signal(SIGTERM, on_stop);
	signal(SIGINT, on_stop);
	while (waitpid(g_server, &status, 0) < 0 && errno == EINTR)
		;
	return 1; /* launchd starts it again */
}
