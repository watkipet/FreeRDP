/**
 * WinPR: Windows Portable Runtime
 * Kerberos keys of Remote Credential Guard, sealed by the client
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include <winpr/config.h>

#include <winpr/crt.h>
#include <winpr/credssp.h>
#include <winpr/crypto.h>
#include <winpr/stream.h>
#include <winpr/synch.h>

#include "../../log.h"
#define TAG WINPR_TAG("sspi.CredSSP.krb_rguard")

/* The sealed secret is the encryption type and the key. Sealing the type too stops a server from
 * using the key with another algorithm. */
#define KRB_RGUARD_TYPE_LEN 4u

/* One secret for the process, not one for every connection: after a reconnect, the server still has
 * tickets with keys from before. */
static BYTE g_SealingKey[32] = WINPR_C_ARRAY_INIT;
static INIT_ONCE g_SealingKeyOnce = INIT_ONCE_STATIC_INIT;

WINPR_ATTR_NODISCARD
static BOOL CALLBACK create_sealing_key(WINPR_ATTR_UNUSED PINIT_ONCE once,
                                        WINPR_ATTR_UNUSED PVOID param,
                                        WINPR_ATTR_UNUSED PVOID* context)
{
	return winpr_RAND(g_SealingKey, sizeof(g_SealingKey)) == 0;
}

BOOL winpr_krb_rguard_key_seal(UINT32 enctype, const BYTE* key, size_t keyLen, SecBuffer* output)
{
	BYTE secret[KRB_RGUARD_TYPE_LEN + WINPR_KRB_RGUARD_MAX_KEY_LEN] = WINPR_C_ARRAY_INIT;

	if (!key || (keyLen == 0) || (keyLen > WINPR_KRB_RGUARD_MAX_KEY_LEN) || !output)
		return FALSE;
	if (!InitOnceExecuteOnce(&g_SealingKeyOnce, create_sealing_key, nullptr, nullptr))
		return FALSE;

	wStream sbuffer = WINPR_C_ARRAY_INIT;
	wStream* s = Stream_StaticInit(&sbuffer, secret, sizeof(secret));
	Stream_Write_UINT32(s, enctype);
	Stream_Write(s, key, keyLen);

	const BOOL rc = winpr_ntlm_rguard_secrets_seal(g_SealingKey, sizeof(g_SealingKey), secret,
	                                               Stream_GetPosition(s), output);
	SecureZeroMemory(secret, sizeof(secret));
	return rc;
}

BOOL winpr_krb_rguard_key_unseal(UINT32 enctype, const BYTE* blob, size_t blobLen,
                                 SecBuffer* output)
{
	BOOL rc = FALSE;
	SecBuffer secret = WINPR_C_ARRAY_INIT;

	if (!blob || !output)
		return FALSE;
	if (!InitOnceExecuteOnce(&g_SealingKeyOnce, create_sealing_key, nullptr, nullptr))
		return FALSE;
	if (!winpr_ntlm_rguard_secrets_unseal(g_SealingKey, sizeof(g_SealingKey), blob, blobLen,
	                                      &secret))
		return FALSE;

	if (secret.cbBuffer > KRB_RGUARD_TYPE_LEN)
	{
		wStream sbuffer = WINPR_C_ARRAY_INIT;
		wStream* s = Stream_StaticConstInit(&sbuffer, secret.pvBuffer, secret.cbBuffer);
		const UINT32 sealedType = Stream_Get_UINT32(s);
		const size_t keyLen = Stream_GetRemainingLength(s);

		if (sealedType != enctype)
			WLog_ERR(TAG, "the key has encryption type %" PRIu32 ", not %" PRIu32, sealedType,
			         enctype);
		else if (sspi_SecBufferAlloc(output, (ULONG)keyLen))
		{
			Stream_Read(s, output->pvBuffer, keyLen);
			rc = TRUE;
		}
	}

	SecureZeroMemory(secret.pvBuffer, secret.cbBuffer);
	sspi_SecBufferFree(&secret);
	return rc;
}
