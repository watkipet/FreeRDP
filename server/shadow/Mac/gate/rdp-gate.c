/* rdp-gate: the one RDP port of a Mac with several desktop sessions.
 *
 * usage: rdp-gate PORT[,PORT...] ETC_DIR STATE_DIR GREETER [CREDSSP REALM]
 *
 * Reads the first packet of a connection (the X.224 connection request, which RDP sends in clear)
 * without consuming it, and decides whose connection it is from, in this order:
 *   1. the routing token that rdp-greeter put in its redirect:  "Cookie: msts=gate<uid>"
 *      (or "msts=ask", from a user's server that got no password: always the greeter)
 *   2. the user name hint that most clients send:               "Cookie: mstshash=<name>"
 *   3. for a client that sends neither: what rdp-greeter found out for its address just now, once.
 *      This is for clients that don't follow the redirect.
 * But a client that can do Network Level Authentication goes to CREDSSP first, see rdp-credssp.c.
 * If that user's server runs, the bytes are passed both ways as they are: TLS is between the
 * client and the user's server, which checks the password itself. None of the three hints is
 * trusted for access, they only choose the server. Otherwise rdp-greeter takes the connection.
 *
 * One process per connection. Needs no privileges; run it as an account that owns nothing.
 */
#include "common.h"

#define MAX_CONNECTIONS 128
#define MAX_PER_ADDRESS 8
#define MAX_PORTS 4
#define FIRST_PACKET_S 10
#define LOGIN_S 60        /* a client that has got less than LOGIN_BYTES by then isn't logged in: */
#define LOGIN_BYTES 20000 /* the handshake is far smaller, and the first picture far larger */
#define HINT_MAX 9        /* mstsc cuts the user name hint off after this many characters */

/* Wait for the whole first packet, without consuming it. Returns its length, or 0. */
static size_t peek_first_packet(int fd, unsigned char* buf, size_t size)
{
	const time_t end = time(NULL) + FIRST_PACKET_S;
	while (time(NULL) < end)
	{
		struct pollfd p = { .fd = fd, .events = POLLIN };
		if (poll(&p, 1, 1000) < 0 && errno != EINTR)
			return 0;
		const ssize_t got = recv(fd, buf, size, MSG_PEEK | MSG_DONTWAIT);
		if (got == 0)
			return 0;
		if (got < 0)
		{
			if (errno == EAGAIN || errno == EINTR)
				continue;
			return 0;
		}
		if (buf[0] != 3) /* TPKT version */
			return 0;
		if (got >= 4)
		{
			const size_t need = ((size_t)buf[2] << 8) | buf[3];
			if (need < 11 || need > size)
				return 0;
			if ((size_t)got >= need)
				return need;
		}
		usleep(20000); /* poll returns at once while a part is waiting */
	}
	return 0;
}

/* True if a hint that may be cut off could also be the start of another member's name. */
static bool ambiguous(const char* name, const gate_user* u)
{
	char line[256] = { 0 };
	const struct group* g = getgrnam(USERS_GROUP);
	if (!g)
		return true;
	for (char** m = g->gr_mem; *m; m++)
		if (strncasecmp(*m, name, strlen(name)) == 0 && strcasecmp(*m, u->name) != 0)
			return true;
	/* the members of nested groups aren't listed, so then nobody can tell */
	FILE* p = popen("/usr/bin/dscl . -read /Groups/" USERS_GROUP " NestedGroups 2>/dev/null", "r");
	if (!p)
		return true;
	const bool nested = fgets(line, sizeof(line), p) && strncmp(line, "NestedGroups:", 13) == 0;
	pclose(p);
	return nested;
}

/* Fills in *u and returns true if the packet or the client's address says who it is. */
static bool who(const unsigned char* pkt, size_t len, const char* state, const char* client,
                gate_user* u, const char** how)
{
	static const char cookie[] = "Cookie: ";
	char text[256] = { 0 }, path[1024];
	unsigned uid = 0;
	snprintf(path, sizeof(path), "%s/client-%s", state, client);
	*how = "no hint";
	for (size_t i = 11, o = 0; i < len && pkt[i] != '\r' && o < sizeof(text) - 1; i++)
		text[o++] = (char)pkt[i];
	if (strncmp(text, cookie, sizeof(cookie) - 1) == 0)
	{
		const char* c = text + sizeof(cookie) - 1;
		if (sscanf(c, "msts=gate%u", &uid) == 1)
		{
			*how = "redirected";
			unlink(path); /* this client follows redirects */
			return allowed(getpwuid(uid), u);
		}
		if (strcmp(c, "msts=" ASK_TOKEN) == 0)
		{
			*how = "no password";
			return false;
		}
		if (strncmp(c, "mstshash=", 9) == 0)
		{
			char name[128];
			short_name(c + 9, name, sizeof(name));
			*how = "hint";
			if (find_user(name, u))
			{
				if (strlen(c + 9) != HINT_MAX || !ambiguous(name, u))
					return true;
				*how = "hint that may be cut off";
				return false;
			}
			/* or cut off, perhaps to the domain alone, as in "DOMAIN\\". The greeter gets the
			 * whole name. */
			*how = name[0] ? "hint that names no user of ours" : "hint without a name";
			return false;
		}
	}
	/* Only for clients that send no hint at all: those may not follow redirects either. */
	struct stat st;
	FILE* f = fopen(path, "r");
	if (!f)
		return false;
	const bool ok = fstat(fileno(f), &st) == 0 && time(NULL) - st.st_mtime < REMEMBER_S &&
	                fscanf(f, "%u", &uid) == 1;
	fclose(f);
	unlink(path);
	if (!ok)
		return false;
	*how = "remembered address";
	return allowed(getpwuid(uid), u);
}

typedef struct
{
	int from, to;
	size_t len, off, total;
	bool eof, shut;
	unsigned char data[128 * 1024];
} pipe_dir;

/* Move what can be moved. False when the connection broke. */
static bool pump(pipe_dir* d)
{
	if (d->len == 0 && !d->eof)
	{
		const ssize_t got = recv(d->from, d->data, sizeof(d->data), 0);
		if (got > 0)
		{
			d->len = (size_t)got;
			d->off = 0;
			d->total += d->len;
		}
		else if (got == 0)
			d->eof = true;
		else if (errno != EAGAIN && errno != EINTR)
			return false;
	}
	while (d->len > 0)
	{
		const ssize_t put = send(d->to, d->data + d->off, d->len, 0);
		if (put < 0)
			return errno == EAGAIN || errno == EINTR || errno == ENOBUFS;
		d->off += (size_t)put;
		d->len -= (size_t)put;
	}
	if (d->eof && !d->shut)
	{
		shutdown(d->to, SHUT_WR);
		d->shut = true;
	}
	return true;
}

static void splice_to(int client, const gate_user* u, int port)
{
	static pipe_dir up, down;
	const int one = 1, idle = 60, every = 15, probes = 4;
	struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port) };
	to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	const int server = socket(AF_INET, SOCK_STREAM, 0);
	if (server < 0 || connect(server, (struct sockaddr*)&to, sizeof(to)) != 0)
	{
		say("can't reach %s's server: %s", u->name, strerror(errno));
		return;
	}
	/* again, now that we are connected: the server may have ended and somebody else taken its port */
	if (!listener_is(port, u->uid))
	{
		say("%s's server has gone", u->name);
		return;
	}
	const int fds[2] = { client, server };
	for (int i = 0; i < 2; i++)
	{
		setsockopt(fds[i], IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
		setsockopt(fds[i], SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
		setsockopt(fds[i], SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
		/* a client that vanished gives its place back after two minutes, not two hours */
		setsockopt(fds[i], IPPROTO_TCP, TCP_KEEPALIVE, &idle, sizeof(idle));
		setsockopt(fds[i], IPPROTO_TCP, TCP_KEEPINTVL, &every, sizeof(every));
		setsockopt(fds[i], IPPROTO_TCP, TCP_KEEPCNT, &probes, sizeof(probes));
		fcntl(fds[i], F_SETFL, fcntl(fds[i], F_GETFL) | O_NONBLOCK);
	}
	up.from = down.to = client;
	up.to = down.from = server;
	const time_t login = time(NULL) + LOGIN_S;
	while (!(up.shut && down.shut))
	{
		/* the servers wait without limit for a client that connects and says nothing */
		const bool early = down.total < LOGIN_BYTES;
		if (early && time(NULL) > login)
		{
			say("a client didn't log in within %d s, closed", LOGIN_S);
			break;
		}
		struct pollfd p[2] = { { .fd = client }, { .fd = server } };
		p[0].events = (short)((!up.eof && !up.len ? POLLIN : 0) | (down.len ? POLLOUT : 0));
		p[1].events = (short)((!down.eof && !down.len ? POLLIN : 0) | (up.len ? POLLOUT : 0));
		/* once one side has closed, don't wait for ever for the other */
		const bool closing = up.shut || down.shut;
		const int ready = poll(p, 2, closing ? 5000 : early ? 1000 : -1);
		if (ready < 0 && errno != EINTR)
			break;
		if (ready == 0 && closing)
			break;
		if (ready > 0 && (!pump(&up) || !pump(&down)))
			break;
	}
}

/* True if the client can do Network Level Authentication: MS-RDPBCGR 2.2.1.1.1, RDP_NEG_REQ */
static bool offers_nla(const unsigned char* pkt, size_t len)
{
	size_t at = 11;
	if (len > at + 7 && memcmp(pkt + at, "Cookie:", 7) == 0)
	{
		while (at + 1 < len && !(pkt[at] == '\r' && pkt[at + 1] == '\n'))
			at++;
		at += 2;
	}
	return at + 8 <= len && pkt[at] == 1 && pkt[at + 2] == 8 && pkt[at + 3] == 0 && (pkt[at + 4] & 2);
}

/* True if this address failed to log in with NLA shortly before, see rdp-credssp.c.
 * Not only once: the Remote Desktop program tries again by itself before it tells the user. */
static bool wants_plain(const char* state, const char* client)
{
	char path[1024];
	struct stat st;
	snprintf(path, sizeof(path), "%s/plain-%s", state, client);
	return stat(path, &st) == 0 && time(NULL) - st.st_mtime < PLAIN_S;
}

/* Removes what was remembered for client addresses that didn't come back. */
static void clean_up(const char* state)
{
	static time_t last;
	const time_t now = time(NULL);
	char path[1100];
	struct stat st;
	DIR* d = now - last < 10 ? NULL : opendir(state);
	if (!d)
		return;
	last = now;
	for (struct dirent* e; (e = readdir(d));)
	{
		if (strncmp(e->d_name, "plain-", 6) != 0 && strncmp(e->d_name, "client-", 7) != 0)
			continue;
		snprintf(path, sizeof(path), "%s/%s", state, e->d_name);
		if (lstat(path, &st) == 0 && now - st.st_mtime > PLAIN_S)
			unlink(path);
	}
	closedir(d);
}

static void serve(int client, char** argv)
{
	unsigned char pkt[4096];
	char from[64];
	const char* how = NULL;
	gate_user u = { 0 };
	const char *etc = argv[2], *state = argv[3], *greeter = argv[4];
	peer_address(client, from, sizeof(from));
	const size_t len = peek_first_packet(client, pkt, sizeof(pkt));
	if (len == 0)
		return;
	char fd[16];
	snprintf(fd, sizeof(fd), "%d", client);
	if (argv[5] && offers_nla(pkt, len) && !wants_plain(state, from))
	{
		execl(argv[5], "rdp-credssp", fd, etc, state, greeter, argv[6], (char*)NULL);
		say("can't start %s: %s", argv[5], strerror(errno));
		return;
	}
	const int port = who(pkt, len, state, from, &u, &how) ? server_port(&u) : 0;
	if (port)
	{
		say("%s: %s -> %s", from, how, u.name);
		splice_to(client, &u, port);
		say("%s: %s's connection ended", from, u.name);
		return;
	}
	say("%s: %s -> greeter", from, how);
	execl(greeter, "rdp-greeter", fd, etc, state, (char*)NULL);
	say("can't start %s: %s", greeter, strerror(errno));
}

static int listen_on(int port)
{
	const int on = 1, off = 0;
	struct sockaddr_in6 at = { .sin6_family = AF_INET6,
		                       .sin6_port = htons((uint16_t)port),
		                       .sin6_addr = IN6ADDR_ANY_INIT };
	const int fd = socket(AF_INET6, SOCK_STREAM, 0);
	if (fd < 0)
		return -1;
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
	setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &off, sizeof(off));
	fcntl(fd, F_SETFD, FD_CLOEXEC);
	fcntl(fd, F_SETFL, O_NONBLOCK);
	if (bind(fd, (struct sockaddr*)&at, sizeof(at)) != 0 || listen(fd, 16) != 0)
	{
		say("can't listen on port %d: %s", port, strerror(errno));
		close(fd);
		return -1;
	}
	return fd;
}

int main(int argc, char** argv)
{
	if (argc != 5 && argc != 7)
	{
		fprintf(stderr, "usage: rdp-gate PORT[,PORT...] ETC_DIR STATE_DIR GREETER [CREDSSP REALM]\n");
		return 2;
	}
	const struct rlimit none = { 0, 0 };
	setrlimit(RLIMIT_CORE, &none); /* the greeter holds a password for some seconds */
	/* for the greeter: OpenSSL's built-in paths are those of the folder it was built in */
	setenv("WLOG_LEVEL", "ERROR", 0);
	setenv("OPENSSL_CONF", "/dev/null", 1);
	setenv("OPENSSL_MODULES", "/var/empty", 1);
	signal(SIGPIPE, SIG_IGN);
	struct pollfd ls[MAX_PORTS];
	int ports = 0;
	for (char *next = argv[1], *port; (port = strsep(&next, ",")) && ports < MAX_PORTS; ports++)
	{
		ls[ports] = (struct pollfd){ .fd = listen_on(atoi(port)), .events = POLLIN };
		if (ls[ports].fd < 0)
			return 1;
	}
	say("listening on %d port(s)", ports);
	static struct
	{
		pid_t pid;
		char from[64];
	} child[MAX_CONNECTIONS];
	int running = 0;
	for (;;)
	{
		if (poll(ls, (nfds_t)ports, running ? 1000 : -1) < 0)
			for (int i = 0; i < ports; i++)
				ls[i].revents = 0;
		for (pid_t gone; running > 0 && (gone = waitpid(-1, NULL, WNOHANG)) > 0;)
			for (int i = 0; i < MAX_CONNECTIONS; i++)
				if (child[i].pid == gone)
				{
					child[i].pid = 0;
					running--;
				}
		int c = -1;
		for (int i = 0; c < 0 && i < ports; i++)
			if (ls[i].revents & POLLIN)
			{
				c = accept(ls[i].fd, NULL, NULL);
				if (c < 0)
					usleep(50000);
			}
		if (c < 0)
			continue;
		clean_up(argv[3]);
		fcntl(c, F_SETFL, 0); /* it takes over the listener's O_NONBLOCK */
		char from[64];
		int slot = -1, same = 0;
		peer_address(c, from, sizeof(from));
		struct in6_addr net;
		if (inet_pton(AF_INET6, from, &net) == 1)
		{
			memset(&net.s6_addr[8], 0, 8); /* one host has a whole /64 to pick addresses from */
			inet_ntop(AF_INET6, &net, from, sizeof(from));
		}
		for (int i = 0; i < MAX_CONNECTIONS; i++)
		{
			if (!child[i].pid)
				slot = i;
			else if (strcmp(child[i].from, from) == 0)
				same++;
		}
		if (slot < 0 || same >= MAX_PER_ADDRESS)
		{
			say("%s: too many connections, refused", from);
			close(c);
			continue;
		}
		const pid_t pid = fork();
		if (pid == 0)
		{
			for (int i = 0; i < ports; i++)
				close(ls[i].fd);
			serve(c, argv);
			_exit(0);
		}
		if (pid > 0)
		{
			child[slot].pid = pid;
			strlcpy(child[slot].from, from, sizeof(child[slot].from));
			running++;
		}
		close(c);
	}
}
