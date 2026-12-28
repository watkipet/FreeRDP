/* Shared by rdp-gate, rdp-greeter and rdp-session: who may connect, and whose server is where. */
#pragma once
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <libproc.h>
#include <membership.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* Who may use the service: the members of this local group, people or whole domain groups. */
#define USERS_GROUP "rdp-users"
/* Each user's own server listens on 127.0.0.1, on the first free port from here. */
#define FIRST_PORT 33900
#define PORTS 100
/* Posting this notification makes launchd start the users' servers at once, see rdp-session.c */
#define KNOCK "local.rdp-gate.knock"
/* The routing token with which a user's server sends a client that gave no password to the greeter */
#define ASK_TOKEN "ask"
/* Where a user's server puts a Unix socket for the gate's account: "<uid>-<random>.sock". The folder is
 * open to everyone, so the name can't be known, or somebody else could take it first. */
#define SOCKETS "/var/db/rdp-sessions"
/* What the gate sends there first: the password from NLA, padded with zeros. The server checks it. */
#define PASSWORD_FIELD 256
#define GATE_ACCOUNT "_rdpgate"
#define REMEMBER_S 30 /* how long a greeter's answer for a client address is good, once */
#define PLAIN_S 60    /* how long an address may connect without NLA after a login with it failed */

typedef struct
{
	char name[64];
	uid_t uid;
} gate_user;

static void say(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char* fmt, ...)
{
	char line[512], when[32];
	time_t now = time(NULL);
	struct tm tm;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	for (char* p = line; *p; p++) /* names come from the network */
		if (!isprint((unsigned char)*p))
			*p = '?';
	strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", localtime_r(&now, &tm));
	dprintf(STDERR_FILENO, "%s [%d] %s\n", when, getpid(), line);
}

/* Finds an account that may use the service, by the name typed or by uid. */
static bool allowed(const struct passwd* pw, gate_user* u)
{
	uuid_t user, group;
	int member = 0;
	const struct group* g = getgrnam(USERS_GROUP);
	if (!pw || !g || pw->pw_uid < 500)
		return false;
	u->uid = pw->pw_uid;
	snprintf(u->name, sizeof(u->name), "%s", pw->pw_name);
	return mbr_uid_to_uuid(u->uid, user) == 0 && mbr_gid_to_uuid(g->gr_gid, group) == 0 &&
	       mbr_check_membership(user, group, &member) == 0 && member == 1;
}

static bool find_user(const char* name, gate_user* u)
{
	if (!name[0] || strlen(name) >= sizeof(u->name))
		return false;
	for (const char* p = name; *p; p++)
		if (!isalnum((unsigned char)*p) && !strchr("._-", *p))
			return false;
	return allowed(getpwnam(name), u);
}

/* DOMAIN\user and user@domain both mean the short name here. */
static const char* short_name(const char* full, char* out, size_t size)
{
	const char* slash = strrchr(full, '\\');
	snprintf(out, size, "%s", slash ? slash + 1 : full);
	char* at = strchr(out, '@');
	if (at)
		*at = '\0';
	return out;
}

/* Calls each(port, on loopback only, uid of the program, arg) for every TCP listener. Any local
 * account can listen on a free port and collect the passwords sent there, so ask who listens
 * before connecting. */
static bool each_listener(void (*each)(int, bool, int64_t, void*), void* arg)
{
	char line[512];
	int listeners = 0;
	FILE* p = popen("/usr/sbin/netstat -anv -p tcp", "r");
	if (!p)
		return false;
	while (fgets(line, sizeof(line), p))
	{
		char local[64], state[32];
		int pid = 0;
		if (sscanf(line, "%*s %*s %*s %63s %*s %31s %*s %*s %*s %*s %d", local, state, &pid) != 3 ||
		    strcmp(state, "LISTEN") != 0)
			continue;
		listeners++;
		char* dot = strrchr(local, '.');
		if (!dot)
			continue;
		*dot = '\0';
		const bool loop = strcmp(local, "127.0.0.1") == 0;
		if (!loop && strcmp(local, "*") != 0)
			continue;
		struct proc_bsdshortinfo info = { 0 };
		const bool known =
		    pid > 0 && proc_pidinfo(pid, PROC_PIDT_SHORTBSDINFO, 0, &info, sizeof(info)) == sizeof(info);
		each(atoi(dot + 1), loop, known ? (int64_t)info.pbsi_uid : -1, arg);
	}
	pclose(p);
	if (listeners == 0) /* there is always one: ours */
		say("can't read netstat's output any more: did a macOS update change it?");
	return listeners > 0;
}

typedef struct
{
	int port;
	uid_t uid;
	int found, others;
} listener_query;

static void match_port(int port, bool loop, int64_t uid, void* arg)
{
	listener_query* q = arg;
	(void)loop;
	if (port == q->port)
		uid == (int64_t)q->uid ? q->found++ : q->others++;
}

/* True if the port has a listener and every one of them runs as uid. */
static bool listener_is(int port, uid_t uid)
{
	listener_query q = { .port = port, .uid = uid };
	return each_listener(match_port, &q) && q.found > 0 && q.others == 0;
}

static void match_server(int port, bool loop, int64_t uid, void* arg)
{
	listener_query* q = arg;
	if (loop && port >= FIRST_PORT && port < FIRST_PORT + PORTS && uid == (int64_t)q->uid)
		q->port = port;
}

/* The port of this user's own server, or 0. */
static int server_port(const gate_user* u)
{
	listener_query q = { .uid = u->uid };
	each_listener(match_server, &q);
	return q.port;
}

/* Connects to a Unix socket if a program of this uid listens there. Otherwise -1. */
static int unix_connect(const char* path, uid_t owner)
{
	const int one = 1;
	uid_t uid = 0;
	gid_t gid = 0;
	struct sockaddr_un to = { .sun_family = AF_UNIX };
	if (strlcpy(to.sun_path, path, sizeof(to.sun_path)) >= sizeof(to.sun_path))
		return -1;
	const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0)
		return -1;
	fcntl(fd, F_SETFD, FD_CLOEXEC);
	setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
	if (connect(fd, (struct sockaddr*)&to, sizeof(to)) == 0 && getpeereid(fd, &uid, &gid) == 0 && uid == owner)
		return fd;
	close(fd);
	return -1;
}

/* Calls each(path, arg) for the sockets that this uid has put in SOCKETS, until it returns true. */
static bool each_socket(uid_t uid, bool (*each)(const char*, uid_t, void*), void* arg)
{
	char start[16], path[1100];
	struct stat st;
	bool stop = false;
	const int len = snprintf(start, sizeof(start), "%u-", uid);
	DIR* d = opendir(SOCKETS);
	for (struct dirent* e; d && !stop && (e = readdir(d));)
	{
		if (strncmp(e->d_name, start, (size_t)len) != 0)
			continue;
		snprintf(path, sizeof(path), SOCKETS "/%s", e->d_name);
		if (lstat(path, &st) == 0 && S_ISSOCK(st.st_mode) && st.st_uid == uid)
			stop = each(path, uid, arg);
	}
	if (d)
		closedir(d);
	return stop;
}

static bool try_socket(const char* path, uid_t uid, void* arg)
{
	return (*(int*)arg = unix_connect(path, uid)) >= 0;
}

/* A connection to this user's own server, or -1. */
static int connect_server(const gate_user* u)
{
	int fd = -1;
	each_socket(u->uid, try_socket, &fd);
	return fd;
}

/* The gate lets this address connect without NLA for a while. */
static void allow_without_nla(const char* state, const char* client)
{
	char path[1024];
	snprintf(path, sizeof(path), "%s/plain-%s", state, client);
	const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd >= 0)
		close(fd);
}

static void peer_address(int fd, char* out, size_t size)
{
	struct sockaddr_storage ss = { 0 };
	socklen_t len = sizeof(ss);
	snprintf(out, size, "unknown");
	if (getpeername(fd, (struct sockaddr*)&ss, &len) != 0)
		return;
	if (ss.ss_family == AF_INET)
		inet_ntop(AF_INET, &((struct sockaddr_in*)&ss)->sin_addr, out, (socklen_t)size);
	else if (ss.ss_family == AF_INET6)
	{
		const struct in6_addr* a = &((struct sockaddr_in6*)&ss)->sin6_addr;
		if (IN6_IS_ADDR_V4MAPPED(a))
			inet_ntop(AF_INET, &a->s6_addr[12], out, (socklen_t)size);
		else
			inet_ntop(AF_INET6, a, out, (socklen_t)size);
	}
}
