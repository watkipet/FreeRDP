/* rdp-kerberos: accepts the Kerberos login of one RDP client for rdp-credssp.
 *
 * Started by launchd for each connection to its Unix socket, which only the gate's account may use.
 * It runs as nobody, in the group that may read the Mac's Kerberos keys, so that the program that
 * talks to the network can use the keys for a login but can't read them. FreeRDP's security layer
 * does the work: mstsc logs in with user-to-user Kerberos, which macOS's own GSS library refuses.
 * This build of it has no NTLM.
 *
 * Messages both ways: 1 byte type, 4 bytes length (big endian), data.
 *   A token -> C token (go on) or D token (done), then N gives the client's principal
 *   U data  -> O data (unwrapped)      W data -> O data (wrapped)      anything wrong -> E text, end
 */
#include "common.h"

#include <winpr/ssl.h>
#include <winpr/sspi.h>

#define MAX_MESSAGE 70000

/* MIT Kerberos wants this for macOS's shared ticket store. Tickets stay in memory here. */
int cc_initialize(void* context, int version, int* supported, const char** vendor);
int cc_initialize(void* context, int version, int* supported, const char** vendor)
{
	(void)context, (void)version, (void)supported, (void)vendor;
	return -1;
}

static int g_peer;

static bool all(void* p, size_t n, bool in)
{
	for (char* c = p; n > 0;)
	{
		const ssize_t did = in ? read(g_peer, c, n) : write(g_peer, c, n);
		if (did < 0 && errno == EINTR)
			continue;
		if (did <= 0)
			return false;
		c += did;
		n -= (size_t)did;
	}
	return true;
}

static bool answer(char type, const void* data, size_t n)
{
	unsigned char h[5] = { (unsigned char)type, (unsigned char)(n >> 24), (unsigned char)(n >> 16),
		                   (unsigned char)(n >> 8), (unsigned char)n };
	return all(h, 5, false) && (n == 0 || all((void*)(uintptr_t)data, n, false));
}

static int refuse(const char* what, SECURITY_STATUS status)
{
	char text[256];
	snprintf(text, sizeof(text), "%s: %s", what, GetSecurityStatusString(status));
	answer('E', text, strlen(text));
	return 1;
}

int main(void)
{
	static unsigned char buf[MAX_MESSAGE], work[MAX_MESSAGE];
	const struct rlimit none = { 0, 0 };
	const struct passwd* gate = getpwnam(GATE_ACCOUNT);
	uid_t uid = 0;
	gid_t gid = 0;
	setrlimit(RLIMIT_CORE, &none);
	signal(SIGPIPE, SIG_IGN);
	/* the libraries may write to stdout and stderr, which inetd style makes the same socket */
	g_peer = fcntl(0, F_DUPFD_CLOEXEC, 10);
	const int null = open("/dev/null", O_RDWR);
	if (g_peer < 0 || null < 0 || dup2(null, 0) < 0 || dup2(null, 1) < 0)
		return 1;
	if (!gate || getpeereid(g_peer, &uid, &gid) != 0 || uid != gate->pw_uid)
		return 1;
	alarm(90); /* a login takes a second or two */
	setenv("KRB5_CONFIG", "/usr/local/rdp-gate/etc/krb5.conf", 1);
	setenv("KRB5_KTNAME", "FILE:/etc/krb5.keytab", 1);
	/* No record of the logins seen: anybody could block that file. A repeated login gets nowhere
	 * without its session key, which CredSSP asks for next. */
	setenv("KRB5RCACHENAME", "none:", 1);
	setenv("OPENSSL_CONF", "/dev/null", 1);
	setenv("OPENSSL_MODULES", "/var/empty", 1);
	winpr_InitializeSSL(WINPR_SSL_INIT_DEFAULT);

	SecurityFunctionTableA* t = InitSecurityInterfaceExA(0);
	CredHandle cred = { 0 };
	CtxtHandle ctx = { 0 };
	SecPkgContext_Sizes sizes = { 0 };
	TimeStamp expiry;
	bool begun = false, done = false;
	char package[] = "Negotiate";
	SECURITY_STATUS st =
	    t ? t->AcquireCredentialsHandleA(NULL, package, SECPKG_CRED_INBOUND, NULL, NULL, NULL, NULL, &cred, &expiry)
	      : SEC_E_INTERNAL_ERROR;
	if (st != SEC_E_OK)
		return refuse("no Kerberos keys", st);
	ULONG in_seq = 0, out_seq = 0;
	for (;;)
	{
		unsigned char h[5];
		if (!all(h, 5, true))
			return 0;
		const size_t n = ((size_t)h[1] << 24) | ((size_t)h[2] << 16) | ((size_t)h[3] << 8) | h[4];
		if (n > sizeof(buf) - 1000 || !all(buf, n, true))
			return 1;
		if (h[0] == 'A' && !done)
		{
			ULONG flags = ASC_REQ_MUTUAL_AUTH | ASC_REQ_CONFIDENTIALITY | ASC_REQ_USE_SESSION_KEY;
			SecBuffer in = { (ULONG)n, SECBUFFER_TOKEN, buf }, out = { sizeof(work), SECBUFFER_TOKEN, work };
			SecBufferDesc ins = { SECBUFFER_VERSION, 1, &in }, outs = { SECBUFFER_VERSION, 1, &out };
			st = t->AcceptSecurityContext(&cred, begun ? &ctx : NULL, &ins, flags, SECURITY_NATIVE_DREP, &ctx,
			                              &outs, &flags, &expiry);
			begun = true;
			if (st == SEC_I_COMPLETE_NEEDED || st == SEC_I_COMPLETE_AND_CONTINUE)
			{
				if (t->CompleteAuthToken(&ctx, &outs) != SEC_E_OK)
					return refuse("login refused", SEC_E_INTERNAL_ERROR);
				st = st == SEC_I_COMPLETE_NEEDED ? SEC_E_OK : SEC_I_CONTINUE_NEEDED;
			}
			if (st != SEC_E_OK && st != SEC_I_CONTINUE_NEEDED)
				return refuse("login refused", st);
			done = st == SEC_E_OK;
			if (done && (st = t->QueryContextAttributesA(&ctx, SECPKG_ATTR_SIZES, &sizes)) != SEC_E_OK)
				return refuse("no sizes", st);
			if (done && sizes.cbSecurityTrailer == 0)
				return refuse("the login isn't encrypted", SEC_E_QOP_NOT_SUPPORTED);
			if (!answer(done ? 'D' : 'C', work, out.cbBuffer))
				return 1;
		}
		else if (h[0] == 'N' && done)
		{
			SecPkgContext_AuthIdentity id = { 0 };
			char name[600];
			st = t->QueryContextAttributesA(&ctx, SECPKG_ATTR_AUTH_IDENTITY, &id);
			if (st != SEC_E_OK)
				return refuse("no name", st);
			snprintf(name, sizeof(name), "%s@%s", id.User, id.Domain);
			if (!answer('O', name, strlen(name)))
				return 1;
		}
		else if ((h[0] == 'U' || h[0] == 'W') && done)
		{
			/* the token part comes first, then the data, in one piece */
			const ULONG token = sizes.cbSecurityTrailer;
			ULONG qop = 0;
			if (h[0] == 'U' && n < token)
				return refuse("can't decrypt", SEC_E_INVALID_TOKEN);
			if (h[0] == 'W')
			{
				memmove(buf + token, buf, n);
				memset(buf, 0, token);
			}
			SecBuffer b[2] = { { token, SECBUFFER_TOKEN, buf },
				               { (ULONG)(h[0] == 'U' ? n - token : n), SECBUFFER_DATA, buf + token } };
			SecBufferDesc d = { SECBUFFER_VERSION, 2, b };
			st = h[0] == 'U' ? t->DecryptMessage(&ctx, &d, in_seq++, &qop) : t->EncryptMessage(&ctx, 0, &d, out_seq++);
			if (st != SEC_E_OK)
				return refuse(h[0] == 'U' ? "can't decrypt" : "can't encrypt", st);
			if (h[0] == 'W' && b[0].cbBuffer < token)
			{
				memmove(buf + b[0].cbBuffer, b[1].pvBuffer, b[1].cbBuffer);
				sizes.cbSecurityTrailer = b[0].cbBuffer;
			}
			if (h[0] == 'U' ? !answer('O', b[1].pvBuffer, b[1].cbBuffer)
			                : !answer('O', buf, (size_t)b[0].cbBuffer + b[1].cbBuffer))
				return 1;
		}
		else
			return 1;
		memset_s(buf, sizeof(buf), 0, sizeof(buf));
	}
}
