/* rdp-credssp: Network Level Authentication for the gate, so that the Remote Desktop program asks
 * for the user name and password itself, before it connects.
 *
 * usage: rdp-credssp CLIENT_FD ETC_DIR STATE_DIR GREETER REALM       (started by rdp-gate)
 *
 * Accepts TLS and CredSSP (MS-CSSP) from the client. rdp-kerberos checks the login with the Mac's
 * domain account. Then this program connects to the user's own server, or to a greeter when there
 * is none yet, and passes the decrypted RDP stream on, over TLS again.
 *
 * A Kerberos name alone doesn't prove whose account it is, so it only chooses the server. The user's
 * server gets the password that came with the login and checks it, as it does without NLA; a
 * greeter logs in with it. So this account can open nobody's desktop without their password.
 * The password is held in this process until then. It is not logged.
 */
#include "common.h"

#include <CoreFoundation/CoreFoundation.h>

#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/sha.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>

#define KERBEROS "/var/run/rdp-kerberos.sock"
#define LOGIN_S 60
#define MAX_REQUEST 65000

typedef struct
{
	const unsigned char* p;
	size_t n;
} span;

typedef struct
{
	unsigned char data[MAX_REQUEST + 5000];
	size_t n;
} blob;

static char g_from[64];
static int g_kerberos = -1;

/* ---- the little DER that MS-CSSP needs ---- */

/* Takes one element with this tag off the front of *s. */
static bool der_get(span* s, int tag, span* inside)
{
	if (s->n < 2 || s->p[0] != tag)
		return false;
	size_t head = 2, len = s->p[1];
	if (len & 0x80)
	{
		const size_t bytes = len & 0x7F;
		if (bytes < 1 || bytes > 3 || s->n < 2 + bytes)
			return false;
		len = 0;
		for (size_t i = 0; i < bytes; i++)
			len = len << 8 | s->p[2 + i];
		head += bytes;
	}
	if (len > s->n - head)
		return false;
	*inside = (span){ s->p + head, len };
	s->p += head + len;
	s->n -= head + len;
	return true;
}

/* [n] { OCTET STRING } */
static bool der_get_string(span* s, int n, span* out)
{
	span field;
	return der_get(s, 0xA0 + n, &field) && der_get(&field, 0x04, out);
}

static bool der_get_int(span* s, int n, unsigned* out)
{
	span field, v;
	if (!der_get(s, 0xA0 + n, &field) || !der_get(&field, 0x02, &v) || v.n < 1 || v.n > 4)
		return false;
	for (*out = 0; v.n > 0; v.p++, v.n--)
		*out = *out << 8 | *v.p;
	return true;
}

/* Puts a tag and length before what is in *b. */
static bool der_wrap(blob* b, int tag)
{
	unsigned char head[5];
	size_t h = 0;
	head[h++] = (unsigned char)tag;
	if (b->n >= 0x100)
		head[h++] = 0x82, head[h++] = (unsigned char)(b->n >> 8);
	else if (b->n >= 0x80)
		head[h++] = 0x81;
	head[h++] = (unsigned char)b->n;
	if (b->n > 0xFFFF || b->n + h > sizeof(b->data))
		return false;
	memmove(b->data + h, b->data, b->n);
	memcpy(b->data, head, h);
	b->n += h;
	return true;
}

/* ---- the helper with the keys ---- */

static bool full(int fd, void* p, size_t n, bool in)
{
	for (char* c = p; n > 0;)
	{
		const ssize_t did = in ? read(fd, c, n) : write(fd, c, n);
		if (did < 0 && errno == EINTR)
			continue;
		if (did <= 0)
			return false;
		c += did;
		n -= (size_t)did;
	}
	return true;
}

/* Returns the type of the answer, or 'E'. */
static char kerberos(char type, const void* data, size_t n, blob* out)
{
	unsigned char h[5] = { (unsigned char)type, (unsigned char)(n >> 24), (unsigned char)(n >> 16),
		                   (unsigned char)(n >> 8), (unsigned char)n };
	out->n = 0;
	if (g_kerberos < 0)
		g_kerberos = unix_connect(KERBEROS, 0); /* launchd listens there */
	if (g_kerberos < 0 || !full(g_kerberos, h, 5, false) ||
	    (n && !full(g_kerberos, (void*)(uintptr_t)data, n, false)) || !full(g_kerberos, h, 5, true))
	{
		say("%s: rdp-kerberos doesn't answer", g_from);
		return 'E';
	}
	n = (size_t)h[1] << 24 | (size_t)h[2] << 16 | (size_t)h[3] << 8 | h[4];
	if (n > sizeof(out->data) || !full(g_kerberos, out->data, n, true))
		return 'E';
	out->n = n;
	if (h[0] == 'E')
	{
		for (size_t i = 0; i < n; i++)
			if (!isprint(out->data[i]))
				out->data[i] = '?';
		say("%s: %.*s", g_from, (int)MIN(n, 400), (char*)out->data);
	}
	return (char)h[0];
}

/* ---- CredSSP ---- */

static bool read_request(SSL* ssl, blob* b)
{
	size_t need = 2;
	b->n = 0;
	while (b->n < need)
	{
		const int got = SSL_read(ssl, b->data + b->n, (int)(need - b->n));
		if (got <= 0)
			return false;
		b->n += (size_t)got;
		if (b->n < need)
			continue;
		if (b->data[0] != 0x30)
			return false;
		const size_t bytes = b->data[1] & 0x80 ? b->data[1] & 0x7F : 0;
		if (bytes > 3)
			return false;
		if (b->n < 2 + bytes)
		{
			need = 2 + bytes;
			continue;
		}
		size_t len = bytes ? 0 : b->data[1];
		for (size_t i = 0; i < bytes; i++)
			len = len << 8 | b->data[2 + i];
		need = 2 + bytes + len;
		if (need > MAX_REQUEST)
			return false;
	}
	return true;
}

/* TSRequest with version 6 and one more field: 1 negoTokens or 3 pubKeyAuth */
static bool send_request(SSL* ssl, int field, blob* b)
{
	static const unsigned char version[] = { 0xA0, 3, 2, 1, 6 };
	bool ok = der_wrap(b, 0x04);
	if (field == 1)
		ok = ok && der_wrap(b, 0xA0) && der_wrap(b, 0x30) && der_wrap(b, 0x30);
	ok = ok && der_wrap(b, 0xA0 + field) && b->n + sizeof(version) <= sizeof(b->data);
	if (!ok)
		return false;
	memmove(b->data + sizeof(version), b->data, b->n);
	memcpy(b->data, version, sizeof(version));
	b->n += sizeof(version);
	return der_wrap(b, 0x30) && SSL_write(ssl, b->data, (int)b->n) == (int)b->n;
}

static void binding(unsigned char hash[SHA256_DIGEST_LENGTH], const char* magic, size_t size, span nonce,
                    const ASN1_BIT_STRING* key)
{
	static unsigned char all[4096];
	size_t n = 0;
	memcpy(all, magic, size);
	n += size;
	memcpy(all + n, nonce.p, nonce.n);
	n += nonce.n;
	memcpy(all + n, ASN1_STRING_get0_data(key), (size_t)ASN1_STRING_length(key));
	n += (size_t)ASN1_STRING_length(key);
	SHA256(all, n, hash);
}

typedef struct
{
	char domain[256], user[256], password[256];
} credentials;

static bool utf8(span s, char* out, size_t size)
{
	CFStringRef str = CFStringCreateWithBytes(NULL, s.p, (CFIndex)s.n, kCFStringEncodingUTF16LE, false);
	const bool ok = str && s.n % 2 == 0 && CFStringGetCString(str, out, (CFIndex)size, kCFStringEncodingUTF8);
	if (str)
		CFRelease(str);
	return ok;
}

/* The whole exchange. On success the client is this principal, and sent these credentials. */
static bool credssp(SSL* ssl, const X509* cert, char* principal, size_t size, credentials* c)
{
	static const char to_server[] = "CredSSP Client-To-Server Binding Hash";
	static const char to_client[] = "CredSSP Server-To-Client Binding Hash";
	static blob in, out;
	const ASN1_BIT_STRING* key = X509_get0_pubkey_bitstr(cert);
	unsigned char hash[SHA256_DIGEST_LENGTH], nonce[32];
	bool done = false, bound = false;
	if (!key || ASN1_STRING_length(key) > 3000)
		return false;
	for (int round = 0; round < 12; round++)
	{
		span all, req, f, s, token = { 0 }, auth = { 0 }, pub = { 0 };
		unsigned version = 0, error = 0;
		if (!read_request(ssl, &in))
		{
			/* what the client does when it can't get a Kerberos ticket or the user cancels */
			say("%s: the client ended the login", g_from);
			return false;
		}
		all = (span){ in.data, in.n };
		if (!der_get(&all, 0x30, &req) || !der_get_int(&req, 0, &version))
			return false;
		if (version < 5)
		{
			say("%s: the client's CredSSP version %u is too old (it lacks the 2018 fix)", g_from, version);
			return false;
		}
		if (req.n && req.p[0] == 0xA1)
		{
			span list, item;
			if (!der_get(&req, 0xA1, &f) || !der_get(&f, 0x30, &list) || !der_get(&list, 0x30, &item) ||
			    !der_get_string(&item, 0, &token))
				return false;
		}
		if (req.n && req.p[0] == 0xA2 && !der_get_string(&req, 2, &auth))
			return false;
		if (req.n && req.p[0] == 0xA3 && !der_get_string(&req, 3, &pub))
			return false;
		if (req.n && req.p[0] == 0xA4)
		{
			if (der_get_int(&req, 4, &error))
				say("%s: the client reports error 0x%08x", g_from, error);
			return false;
		}
		if (req.n && req.p[0] == 0xA5)
		{
			if (!der_get_string(&req, 5, &s) || s.n != sizeof(nonce))
				return false;
			memcpy(nonce, s.p, sizeof(nonce));
			s.p = nonce;
		}
		else if (pub.n)
			return false;

		if (!done)
		{
			if (!token.n)
				return false;
			if (token.n > 7 && memcmp(token.p, "NTLMSSP", 7) == 0)
			{
				say("%s: the client offers NTLM only, not Kerberos", g_from);
				return false;
			}
			const char r = kerberos('A', token.p, token.n, &out);
			if (r != 'C' && r != 'D')
				return false;
			done = r == 'D';
			if (out.n && !send_request(ssl, 1, &out))
				return false;
			if (!done || !pub.n)
				continue;
		}
		if (!bound)
		{
			if (!pub.n)
				continue; /* a last empty token */
			if (kerberos('U', pub.p, pub.n, &out) != 'O')
				return false;
			/* the client saw the same TLS certificate that we use: nobody sits in between */
			binding(hash, to_server, sizeof(to_server), (span){ nonce, sizeof(nonce) }, key);
			if (out.n != sizeof(hash) || CRYPTO_memcmp(out.data, hash, sizeof(hash)) != 0)
			{
				say("%s: the client saw another certificate than ours", g_from);
				return false;
			}
			binding(hash, to_client, sizeof(to_client), (span){ nonce, sizeof(nonce) }, key);
			if (kerberos('W', hash, sizeof(hash), &out) != 'O' || !send_request(ssl, 3, &out))
				return false;
			bound = true;
			continue;
		}
		if (!auth.n || kerberos('U', auth.p, auth.n, &out) != 'O')
			return false;
		span creds = { out.data, out.n }, body, inner, pw, dom, usr, pas;
		unsigned type = 0;
		bool ok = der_get(&creds, 0x30, &body) && der_get_int(&body, 0, &type) && type == 1 &&
		          der_get_string(&body, 1, &inner) && der_get(&inner, 0x30, &pw) &&
		          der_get_string(&pw, 0, &dom) && der_get_string(&pw, 1, &usr) &&
		          der_get_string(&pw, 2, &pas) && utf8(dom, c->domain, sizeof(c->domain)) &&
		          utf8(usr, c->user, sizeof(c->user)) && utf8(pas, c->password, sizeof(c->password));
		if (!ok)
			say("%s: the client sent no password (type %u)", g_from, type);
		memset_s(&out, sizeof(out), 0, sizeof(out));
		if (!ok || kerberos('N', NULL, 0, &out) != 'O' || out.n >= size)
			return false;
		memcpy(principal, out.data, out.n);
		principal[out.n] = '\0';
		return strlen(principal) == out.n;
	}
	return false;
}

/* ---- the user's server ---- */

/* A greeter on a socket pair. It gets the credentials through a pipe. */
static int start_greeter(char** argv, const credentials* c)
{
	int pair[2], cred[2];
	char fd[16], cfd[16];
	if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0 || pipe(cred) != 0)
		return -1;
	const pid_t pid = fork();
	if (pid == 0)
	{
		close(pair[0]);
		close(cred[1]);
		close(atoi(argv[1]));
		snprintf(fd, sizeof(fd), "%d", pair[1]);
		snprintf(cfd, sizeof(cfd), "%d", cred[0]);
		execl(argv[4], "rdp-greeter", fd, argv[2], argv[3], cfd, g_from, (char*)NULL);
		_exit(1);
	}
	close(pair[1]);
	close(cred[0]);
	/* less than a pipe holds, so this can't block */
	const bool ok = pid > 0 && write(cred[1], c, sizeof(*c)) == (ssize_t)sizeof(*c);
	close(cred[1]);
	if (!ok)
	{
		close(pair[0]);
		return -1;
	}
	const int one = 1;
	setsockopt(pair[0], SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
	return pair[0];
}

typedef struct
{
	SSL *from, *to;
	size_t off, len;
	bool eof;
	short from_wants, to_wants;
	unsigned char data[64 * 1024];
} flow;

/* Moves what can be moved. False when the connection broke. */
static bool move(flow* f, bool* moved)
{
	f->from_wants = f->to_wants = 0;
	if (f->len == 0 && !f->eof)
	{
		ERR_clear_error();
		const int got = SSL_read(f->from, f->data, sizeof(f->data));
		if (got > 0)
		{
			f->off = 0;
			f->len = (size_t)got;
			*moved = true;
		}
		else
		{
			const int e = SSL_get_error(f->from, got);
			if (e == SSL_ERROR_WANT_READ)
				f->from_wants = POLLIN;
			else if (e == SSL_ERROR_WANT_WRITE)
				f->from_wants = POLLOUT;
			else
				f->eof = true;
		}
	}
	if (f->len > 0)
	{
		ERR_clear_error();
		const int put = SSL_write(f->to, f->data + f->off, (int)f->len);
		if (put > 0)
		{
			f->off += (size_t)put;
			f->len -= (size_t)put;
			*moved = true;
		}
		else
		{
			const int e = SSL_get_error(f->to, put);
			if (e == SSL_ERROR_WANT_READ)
				f->to_wants = POLLIN;
			else if (e == SSL_ERROR_WANT_WRITE)
				f->to_wants = POLLOUT;
			else
				return false;
		}
	}
	return true;
}

static void relay(SSL* client, SSL* server)
{
	static flow up, down;
	const int cfd = SSL_get_fd(client), sfd = SSL_get_fd(server);
	up.from = down.to = client;
	up.to = down.from = server;
	fcntl(cfd, F_SETFL, fcntl(cfd, F_GETFL) | O_NONBLOCK);
	fcntl(sfd, F_SETFL, fcntl(sfd, F_GETFL) | O_NONBLOCK);
	for (;;)
	{
		bool moved = false;
		if (!move(&up, &moved) || !move(&down, &moved))
			return;
		if ((up.eof && !up.len) || (down.eof && !down.len))
			break;
		if (moved)
			continue;
		struct pollfd p[2] = { { .fd = cfd, .events = up.from_wants | down.to_wants },
			                   { .fd = sfd, .events = up.to_wants | down.from_wants } };
		if (poll(p, 2, -1) < 0 && errno != EINTR)
			return;
		/* a side with a full buffer that has gone away: nothing more to wait for */
		for (int i = 0; i < 2; i++)
			if ((p[i].revents & (POLLERR | POLLNVAL)) || ((p[i].revents & POLLHUP) && !(p[i].events & POLLIN)))
				return;
	}
	SSL_shutdown(client);
	SSL_shutdown(server);
}

/* ---- */

int main(int argc, char** argv)
{
	static unsigned char hello[4096], reply[64];
	static const unsigned char confirm[] = { 3, 0, 0, 19, 14, 0xD0, 0, 0, 0x12, 0x34, 0,
		                                     2, 3, 8, 0, 2, 0, 0, 0 }; /* TLS with CredSSP, graphics pipeline */
	char path[1024], principal[256] = { 0 }, name[128];
	static credentials c;
	gate_user u = { 0 };
	const int one = 1, idle = 60, every = 15, probes = 4;
	if (argc != 6)
		return 2;
	const int client = atoi(argv[1]);
	umask(077);
	signal(SIGALRM, SIG_DFL);
	signal(SIGPIPE, SIG_IGN);
	signal(SIGCHLD, SIG_DFL);
	alarm(LOGIN_S);
	peer_address(client, g_from, sizeof(g_from));
	fcntl(client, F_SETFL, fcntl(client, F_GETFL) & ~O_NONBLOCK);
	setsockopt(client, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
	setsockopt(client, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
	setsockopt(client, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
	setsockopt(client, IPPROTO_TCP, TCP_KEEPALIVE, &idle, sizeof(idle));
	setsockopt(client, IPPROTO_TCP, TCP_KEEPINTVL, &every, sizeof(every));
	setsockopt(client, IPPROTO_TCP, TCP_KEEPCNT, &probes, sizeof(probes));

	/* the connection request, which rdp-gate has looked at but left */
	if (!full(client, hello, 4, true))
		return 1;
	const size_t size = (size_t)hello[2] << 8 | hello[3];
	if (size < 11 || size > sizeof(hello) || !full(client, hello + 4, size - 4, true) ||
	    !full(client, (void*)(uintptr_t)confirm, sizeof(confirm), false))
		return 1;

	SSL_CTX* sctx = SSL_CTX_new(TLS_server_method());
	SSL_CTX* cctx = SSL_CTX_new(TLS_client_method());
	if (!sctx || !cctx)
		return 1;
	SSL_CTX_set_min_proto_version(sctx, TLS1_2_VERSION);
	SSL_CTX_set_mode(sctx, SSL_MODE_ENABLE_PARTIAL_WRITE | SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
	SSL_CTX_set_mode(cctx, SSL_MODE_ENABLE_PARTIAL_WRITE | SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
	SSL_CTX_set_options(sctx, SSL_OP_NO_RENEGOTIATION);
	snprintf(path, sizeof(path), "%s/server.crt", argv[2]);
	bool ok = SSL_CTX_use_certificate_chain_file(sctx, path) == 1;
	snprintf(path, sizeof(path), "%s/server.key", argv[2]);
	if (!ok || SSL_CTX_use_PrivateKey_file(sctx, path, SSL_FILETYPE_PEM) != 1)
	{
		say("can't read server.key or server.crt");
		return 1;
	}
	SSL* outer = SSL_new(sctx);
	if (!outer || SSL_set_fd(outer, client) != 1 || SSL_accept(outer) != 1)
	{
		say("%s: the client broke off the TLS handshake", g_from);
		return 1;
	}
	if (!credssp(outer, SSL_get_certificate(outer), principal, sizeof(principal), &c))
	{
		say("%s: no login with NLA", g_from);
		/* perhaps the client can't do Kerberos: it isn't in the domain, or was given an IP address */
		allow_without_nla(argv[3], g_from);
		return 1;
	}
	close(g_kerberos);
	char* realm = strrchr(principal, '@');
	if (!realm || strcmp(realm + 1, argv[5]) != 0)
	{
		say("%s: a login from another realm", g_from);
		return 1;
	}
	*realm = '\0';
	const bool member = strlcpy(name, principal, sizeof(name)) < sizeof(name) && find_user(name, &u);
	int fd = member ? connect_server(&u) : -1;
	say("%s: NLA, %s -> %s", g_from, member ? u.name : "someone who isn't a member",
	    fd >= 0 ? "their server" : "greeter");
	if (fd >= 0)
	{
		unsigned char field[PASSWORD_FIELD] = { 0 };
		strlcpy((char*)field, c.password, sizeof(field));
		const bool sent = full(fd, field, sizeof(field), false);
		memset_s(field, sizeof(field), 0, sizeof(field));
		if (!sent)
			return 1;
	}
	else
	{
		/* the greeter takes the user from here, not what else the client may have typed */
		strlcpy(c.user, principal, sizeof(c.user));
		fd = start_greeter(argv, &c);
	}
	memset_s(&c, sizeof(c), 0, sizeof(c));
	/* The same request again: the server's answer later repeats what the client asked for. */
	if (fd < 0 || !full(fd, hello, size, false) || !full(fd, reply, 4, true) ||
	    reply[3] < 5 || reply[2] || reply[3] > sizeof(reply) || !full(fd, reply + 4, (size_t)reply[3] - 4, true))
	{
		say("%s: %s's server doesn't answer", g_from, u.name);
		return 1;
	}
	SSL* inner = SSL_new(cctx); /* no certificate check: getpeereid told who it is */
	if (!inner || SSL_set_fd(inner, fd) != 1 || SSL_connect(inner) != 1)
	{
		say("%s: no TLS with %s's server", g_from, u.name);
		return 1;
	}
	alarm(0);
	relay(outer, inner);
	say("%s: %s's connection ended", g_from, member ? u.name : "the");
	return 0;
}
