#include <winpr/crt.h>
#include <winpr/sspi.h>
#include <winpr/credssp.h>

/* The seal of the Kerberos keys of Remote Credential Guard (winpr_krb_rguard_key_seal / _unseal) */

#define AES256_CTS_HMAC_SHA1 18
#define RC4_HMAC 23

#define CHECK(condition)                                                              \
	do                                                                                \
	{                                                                                 \
		if (!(condition))                                                             \
		{                                                                             \
			(void)fprintf(stderr, "line %d: %s is not true\n", __LINE__, #condition); \
			goto out;                                                                 \
		}                                                                             \
	} while (0)

WINPR_ATTR_NODISCARD
static BOOL contains(const SecBuffer* buffer, const BYTE* data, size_t length)
{
	for (size_t i = 0; i + length <= buffer->cbBuffer; i++)
	{
		if (memcmp((const BYTE*)buffer->pvBuffer + i, data, length) == 0)
			return TRUE;
	}
	return FALSE;
}

int TestKrbRguardKey(int argc, char* argv[])
{
	WINPR_UNUSED(argc);
	WINPR_UNUSED(argv);

	int rc = -1;
	BYTE key[WINPR_KRB_RGUARD_MAX_KEY_LEN + 1];
	for (size_t i = 0; i < sizeof(key); i++)
		key[i] = (BYTE)(i * 7 + 1);
	SecBuffer sealed = WINPR_C_ARRAY_INIT;
	SecBuffer again = WINPR_C_ARRAY_INIT;
	SecBuffer opened = WINPR_C_ARRAY_INIT;

	CHECK(winpr_krb_rguard_key_seal(AES256_CTS_HMAC_SHA1, key, 32, &sealed));
	CHECK(!contains(&sealed, key, 8));
	CHECK(winpr_krb_rguard_key_unseal(AES256_CTS_HMAC_SHA1, sealed.pvBuffer, sealed.cbBuffer,
	                                  &opened));
	CHECK((opened.cbBuffer == 32) && (memcmp(opened.pvBuffer, key, 32) == 0));
	sspi_SecBufferFree(&opened);

	/* the same key looks different every time */
	CHECK(winpr_krb_rguard_key_seal(AES256_CTS_HMAC_SHA1, key, 32, &again));
	CHECK((again.cbBuffer == sealed.cbBuffer) &&
	      (memcmp(again.pvBuffer, sealed.pvBuffer, sealed.cbBuffer) != 0));

	/* not with another algorithm, changed, cut off, or unsealed */
	CHECK(!winpr_krb_rguard_key_unseal(RC4_HMAC, sealed.pvBuffer, sealed.cbBuffer, &opened));
	CHECK(!winpr_krb_rguard_key_unseal(AES256_CTS_HMAC_SHA1, sealed.pvBuffer, sealed.cbBuffer - 1,
	                                   &opened));
	CHECK(!winpr_krb_rguard_key_unseal(AES256_CTS_HMAC_SHA1, key, sizeof(key), &opened));
	((BYTE*)sealed.pvBuffer)[sealed.cbBuffer - 1] ^= 1;
	CHECK(!winpr_krb_rguard_key_unseal(AES256_CTS_HMAC_SHA1, sealed.pvBuffer, sealed.cbBuffer,
	                                   &opened));
	CHECK(!opened.pvBuffer);

	sspi_SecBufferFree(&sealed);
	CHECK(!winpr_krb_rguard_key_seal(AES256_CTS_HMAC_SHA1, key, 0, &sealed));
	CHECK(!winpr_krb_rguard_key_seal(AES256_CTS_HMAC_SHA1, key, sizeof(key), &sealed));
	rc = 0;
out:
	sspi_SecBufferFree(&sealed);
	sspi_SecBufferFree(&again);
	sspi_SecBufferFree(&opened);
	return rc;
}
