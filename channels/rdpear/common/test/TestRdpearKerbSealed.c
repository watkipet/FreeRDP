#include <stdio.h>
#include <string.h>

#include <krb5.h>

#include <winpr/asn1.h>
#include <winpr/credssp.h>
#include <winpr/nt.h>
#include <winpr/sspi.h>
#include <winpr/stream.h>

#include <rdpear-common/rdpear_common.h>
#include <rdpear-common/rdpear_asn1.h>
#include <rdpear-common/rdpear_kerb.h>

/* A server must never see the key of a ticket-granting ticket, whatever it asks the client for. */

WINPR_ATTR_NODISCARD
krb5_error_code encode_krb5_enc_kdc_rep_part(const krb5_enc_kdc_rep_part* rep,
                                             krb5_data** code_out);
WINPR_ATTR_NODISCARD
krb5_error_code decode_krb5_enc_kdc_rep_part(const krb5_data* code,
                                             krb5_enc_kdc_rep_part** rep_out);
WINPR_ATTR_NODISCARD
krb5_error_code decode_krb5_authenticator(const krb5_data* code, krb5_authenticator** rep_out);
void KRB5_CALLCONV krb5_free_enc_kdc_rep_part(krb5_context ctx, krb5_enc_kdc_rep_part* rep);

#define ENCTYPE ENCTYPE_AES256_CTS_HMAC_SHA1_96
#define KEY_LENGTH 32
#define ENC_TGS_REP_PART_TAG 0x7A
#define KERB_KEY_LIST_REP 162
#define KRB_AP_ERR_BAD_INTEGRITY 31
#define STATUS_OFFSET 44 /* in an answer: payload, NDR and object headers, CallId */

static BYTE tgtKey[KEY_LENGTH] = "the session key of my own ticket";
static BYTE newKey[KEY_LENGTH] = "the session key of a new ticket!";

typedef struct
{
	const void* data;
	size_t length;
} Bytes;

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
static BOOL contains(const wStream* s, const BYTE* data, size_t length)
{
	const BYTE* buffer = Stream_Buffer(s);
	for (size_t i = 0; i + length <= Stream_GetPosition(s); i++)
	{
		if (memcmp(&buffer[i], data, length) == 0)
			return TRUE;
	}
	return FALSE;
}

/* ========================== the calls of the server, in NDR ========================== */

static void write_pad4(wStream* s)
{
	while (Stream_GetPosition(s) % 4)
		Stream_Write_UINT8(s, 0);
}

static void write_buffer(wStream* s, Bytes bytes)
{
	Stream_Write_UINT32(s, (UINT32)bytes.length);
	Stream_Write(s, bytes.data, bytes.length);
	write_pad4(s);
}

/** every pointer needs another number */
static void write_referent(wStream* s)
{
	Stream_Write_UINT32(s, 0x00030000 + (UINT32)Stream_GetPosition(s));
}

static void write_asn1(wStream* s, Bytes bytes)
{
	Stream_Write_UINT32(s, 0); /* Pdu */
	Stream_Write_UINT32(s, (UINT32)bytes.length);
	write_referent(s);
	write_buffer(s, bytes);
}

static void write_key(wStream* s, Bytes key)
{
	Stream_Write_UINT32(s, 0); /* reserved1 */
	Stream_Write_UINT32(s, ENCTYPE);
	Stream_Write_UINT32(s, (UINT32)key.length);
	write_referent(s);
	write_buffer(s, key);
}

WINPR_ATTR_NODISCARD
static wStream* start_call(UINT16 callId)
{
	const BYTE header[] = { 0x01, 0x10, 0x08, 0x00, 0xcc, 0xcc, 0xcc, 0xcc };
	wStream* s = Stream_New(nullptr, 4096);
	if (!s)
		return nullptr;
	Stream_Zero(s, 16); /* payload header */
	Stream_Write(s, header, sizeof(header));
	Stream_Write_UINT32(s, 0); /* length, see finish_call */
	Stream_Write_UINT32(s, 0);
	Stream_Write_UINT32(s, 0x00020000); /* referent */
	Stream_Write_UINT32(s, 0);          /* align 8 */
	Stream_Write_UINT16(s, callId);
	Stream_Write_UINT16(s, callId); /* discriminant */
	return s;
}

/** @return the answer of the client */
WINPR_ATTR_NODISCARD
static wStream* finish_call(krb5_context krb, wStream* s)
{
	while (Stream_GetPosition(s) % 8)
		Stream_Write_UINT8(s, 0);
	const size_t length = Stream_GetPosition(s);
	(void)Stream_SetPosition(s, 24);
	Stream_Write_UINT32(s, (UINT32)(length - 32));
	(void)Stream_SetPosition(s, length);

	wStream* answer = nullptr;
	wStream* packet = rdpear_encodePayload(RDPEAR_PACKAGE_KERBEROS, s);
	if (packet)
		answer =
		    rdpear_kerb_service(krb, nullptr, 0, Stream_Buffer(packet), Stream_GetPosition(packet));
	Stream_Free(packet, TRUE);
	Stream_Free(s, TRUE);
	return answer;
}

/** The server got this from the KDC and asks the client to decrypt it. */
WINPR_ATTR_NODISCARD
static wStream* unpack_reply(krb5_context krb, Bytes key, UINT32 usage, Bytes encrypted)
{
	wStream* s = start_call(RemoteCallKerbUnpackKdcReplyBody);
	if (!s)
		return nullptr;
	Stream_Write_UINT32(s, 0x00020004); /* EncryptedData */
	Stream_Write_UINT32(s, 0x00020008); /* Key */
	Stream_Write_UINT32(s, 0);          /* StrengthenKey */
	Stream_Write_UINT32(s, 0x1a);       /* Pdu */
	Stream_Write_UINT32(s, usage);
	write_asn1(s, encrypted);
	write_key(s, key);
	return finish_call(krb, s);
}

WINPR_ATTR_NODISCARD
static wStream* build_auth_data(krb5_context krb, Bytes key, UINT32 usage, Bytes plain)
{
	wStream* s = start_call(RemoteCallKerbBuildEncryptedAuthData);
	if (!s)
		return nullptr;
	Stream_Write_UINT32(s, usage);
	Stream_Write_UINT32(s, 0x00020004); /* Key */
	Stream_Write_UINT32(s, 0x00020008); /* PlainAuthData */
	write_key(s, key);
	write_asn1(s, plain);
	return finish_call(krb, s);
}

static void write_text(wStream* s, const char* text, UINT32 referent)
{
	const UINT16 size = (UINT16)(strlen(text) * sizeof(WCHAR));
	Stream_Write_UINT16(s, size);
	Stream_Write_UINT16(s, size);
	Stream_Write_UINT32(s, referent);
}

static void write_text_data(wStream* s, const char* text)
{
	const UINT32 length = (UINT32)strlen(text);
	Stream_Write_UINT32(s, length);
	Stream_Write_UINT32(s, 0);
	Stream_Write_UINT32(s, length);
	for (UINT32 i = 0; i < length; i++)
		Stream_Write_UINT16(s, (UINT16)text[i]);
	write_pad4(s);
}

WINPR_ATTR_NODISCARD
static wStream* create_authenticator(krb5_context krb, Bytes key, Bytes subkey)
{
	const BYTE noAuthData[] = { 0x30, 0x00 };
	wStream* s = start_call(RemoteCallKerbCreateApReqAuthenticator);
	if (!s)
		return nullptr;
	Stream_Write_UINT32(s, 0x00020004); /* EncryptionKey */
	Stream_Write_UINT32(s, 4711);       /* SequenceNumber */
	Stream_Write_UINT32(s, 0x00020008); /* ClientName */
	Stream_Write_UINT32(s, 0x0002000c); /* ClientRealm */
	Stream_Write_UINT32(s, 0x00020010); /* SkewTime */
	Stream_Write_UINT32(s, 0x00020014); /* SubKey */
	Stream_Write_UINT32(s, 0x00020018); /* AuthData */
	Stream_Write_UINT32(s, 0);          /* GssChecksum */
	Stream_Write_UINT32(s, KRB5_KEYUSAGE_TGS_REQ_AUTH);
	write_key(s, key);
	Stream_Write_UINT16(s, 1); /* NameType */
	Stream_Write_UINT16(s, 1); /* nameCount */
	Stream_Write_UINT32(s, 0x0002001c);
	Stream_Write_UINT32(s, 1);
	write_text(s, "user", 0x00020020);
	write_text_data(s, "user");
	write_text(s, "EXAMPLE.COM", 0x00020024);
	write_text_data(s, "EXAMPLE.COM");
	while (Stream_GetPosition(s) % 8)
		Stream_Write_UINT8(s, 0);
	Stream_Write_UINT64(s, 0); /* SkewTime */
	write_key(s, subkey);
	write_asn1(s, (Bytes){ noAuthData, sizeof(noAuthData) });
	return finish_call(krb, s);
}

WINPR_ATTR_NODISCARD
static wStream* pack_ap_reply(krb5_context krb, Bytes key, Bytes body)
{
	wStream* s = start_call(RemoteCallKerbPackApReply);
	if (!s)
		return nullptr;
	Stream_Write_UINT32(s, 0x00020004); /* Reply */
	Stream_Write_UINT32(s, 0x00020008); /* ReplyBody */
	Stream_Write_UINT32(s, 0x0002000c); /* SessionKey */
	write_asn1(s, body);
	write_asn1(s, body);
	write_key(s, key);
	return finish_call(krb, s);
}

/** @return the NDR part of an answer */
WINPR_ATTR_NODISCARD
static BOOL get_ndr(const wStream* answer, WinPrAsn1_OctetString* ndr)
{
	WinPrAsn1Decoder outer = WinPrAsn1Decoder_init();
	WinPrAsn1Decoder inner = WinPrAsn1Decoder_init();
	WinPrAsn1_OctetString package = WINPR_C_ARRAY_INIT;
	BOOL error = FALSE;
	WinPrAsn1Decoder_InitMem(&outer, WINPR_ASN1_DER, Stream_Buffer(answer),
	                         Stream_GetPosition(answer));
	return WinPrAsn1DecReadSequence(&outer, &inner) &&
	       WinPrAsn1DecReadContextualOctetString(&inner, 1, &error, &package, FALSE) &&
	       WinPrAsn1DecReadContextualOctetString(&inner, 2, &error, ndr, FALSE);
}

WINPR_ATTR_NODISCARD
static UINT32 read_uint32(const wStream* answer, size_t offset)
{
	WinPrAsn1_OctetString ndr = WINPR_C_ARRAY_INIT;
	if (!answer || !get_ndr(answer, &ndr) || (ndr.len < offset + 4))
		return UINT32_MAX;
	return ndr.data[offset] | ((UINT32)ndr.data[offset + 1] << 8) |
	       ((UINT32)ndr.data[offset + 2] << 16) | ((UINT32)ndr.data[offset + 3] << 24);
}

WINPR_ATTR_NODISCARD
static BOOL is_failure(const wStream* answer)
{
	return read_uint32(answer, STATUS_OFFSET) == (UINT32)STATUS_INVALID_PARAMETER;
}

/* ========================== the KDC ========================== */

WINPR_ATTR_NODISCARD
static wStream* encrypt_with_tgt(krb5_context krb, UINT32 usage, krb5_data plain)
{
	krb5_keyblock key = { .enctype = ENCTYPE, .length = KEY_LENGTH, .contents = tgtKey };
	size_t length = 0;
	wStream* result = nullptr;
	krb5_enc_data enc = WINPR_C_ARRAY_INIT;
	if (krb5_c_encrypt_length(krb, ENCTYPE, plain.length, &length))
		return nullptr;
	enc.ciphertext.length = (unsigned int)length;
	enc.ciphertext.data = malloc(length);
	if (enc.ciphertext.data &&
	    !krb5_c_encrypt(krb, &key, (krb5_keyusage)usage, nullptr, &plain, &enc))
		result = rdpear_enc_EncryptedData(ENCTYPE, &enc.ciphertext);
	free(enc.ciphertext.data);
	return result;
}

/** @return the encrypted part of a reply with a ticket for the service */
WINPR_ATTR_NODISCARD
static wStream* kdc_reply(krb5_context krb, const char* service, krb5_preauthtype paType)
{
	krb5_octet paData[] = { 1, 2, 3 };
	krb5_pa_data pa = { .pa_type = paType, .length = sizeof(paData), .contents = paData };
	krb5_pa_data* padata[] = { &pa, nullptr };
	krb5_octet ip[] = { 192, 0, 2, 1 };
	krb5_address address = { .addrtype = ADDRTYPE_INET, .length = sizeof(ip), .contents = ip };
	krb5_address* addresses[] = { &address, nullptr };
	krb5_keyblock session = { .enctype = ENCTYPE, .length = KEY_LENGTH, .contents = newKey };
	krb5_last_req_entry never = WINPR_C_ARRAY_INIT;
	krb5_last_req_entry* lastReq[] = { &never, nullptr };
	krb5_enc_kdc_rep_part part = { .session = &session, .last_req = lastReq, .nonce = 4711 };
	krb5_data* plain = nullptr;
	wStream* result = nullptr;

	part.flags = TKT_FLG_RENEWABLE | TKT_FLG_FORWARDABLE;
	part.times.authtime = 1000000;
	part.times.starttime = 1100000;
	part.times.endtime = 2000000;
	part.times.renew_till = 3000000;
	part.caddrs = addresses;
	part.enc_padata = padata;
	if (krb5_parse_name(krb, service, &part.server))
		return nullptr;
	if (!encode_krb5_enc_kdc_rep_part(&part, &plain))
		result = encrypt_with_tgt(krb, KRB5_KEYUSAGE_TGS_REP_ENCPART_SESSKEY, *plain);
	krb5_free_data(krb, plain);
	krb5_free_principal(krb, part.server);
	return result;
}

/** @return the decrypted reply in the answer of the client, nullptr if there is none */
WINPR_ATTR_NODISCARD
static krb5_enc_kdc_rep_part* find_reply(const wStream* answer)
{
	BYTE* buffer = Stream_Buffer(answer);
	const size_t length = Stream_GetPosition(answer);
	for (size_t i = 0; i < length; i++)
	{
		krb5_enc_kdc_rep_part* reply = nullptr;
		const krb5_data data = { .length = (unsigned int)(length - i), .data = (char*)&buffer[i] };
		if ((buffer[i] == ENC_TGS_REP_PART_TAG) && !decode_krb5_enc_kdc_rep_part(&data, &reply))
			return reply;
	}
	return nullptr;
}

/* ========================== tests ========================== */

WINPR_ATTR_NODISCARD
static BOOL test_ticket(krb5_context krb, Bytes sealedTgt, const char* service, BOOL isSealed)
{
	BOOL rc = FALSE;
	SecBuffer opened = WINPR_C_ARRAY_INIT;
	wStream* answer = nullptr;
	krb5_enc_kdc_rep_part* reply = nullptr;
	wStream* encrypted = kdc_reply(krb, service, KRB5_PADATA_PAC_OPTIONS);

	(void)printf("a ticket for %s\n", service);
	CHECK(encrypted);
	answer = unpack_reply(krb, sealedTgt, KRB5_KEYUSAGE_TGS_REP_ENCPART_SESSKEY,
	                      (Bytes){ Stream_Buffer(encrypted), Stream_GetPosition(encrypted) });
	CHECK(answer);
	CHECK(!contains(answer, tgtKey, sizeof(tgtKey)));
	CHECK(contains(answer, newKey, sizeof(newKey)) == !isSealed);

	reply = find_reply(answer);
	CHECK(reply);
	CHECK(reply->nonce == 4711);
	CHECK(reply->flags == (TKT_FLG_RENEWABLE | TKT_FLG_FORWARDABLE));
	CHECK(reply->times.authtime == 1000000);
	CHECK(reply->times.starttime == 1100000);
	CHECK(reply->times.endtime == 2000000);
	CHECK(reply->times.renew_till == 3000000);
	CHECK(reply->caddrs && reply->caddrs[0] && (reply->caddrs[0]->length == 4));
	CHECK(reply->enc_padata && reply->enc_padata[0] && !reply->enc_padata[1]);
	CHECK(reply->enc_padata[0]->pa_type == KRB5_PADATA_PAC_OPTIONS);
	CHECK(reply->session->enctype == ENCTYPE);
	if (isSealed)
	{
		CHECK(winpr_krb_rguard_key_unseal(ENCTYPE, reply->session->contents, reply->session->length,
		                                  &opened));
		CHECK((opened.cbBuffer == KEY_LENGTH) &&
		      (memcmp(opened.pvBuffer, newKey, KEY_LENGTH) == 0));
	}
	rc = TRUE;
out:
	sspi_SecBufferFree(&opened);
	if (reply)
		krb5_free_enc_kdc_rep_part(krb, reply);
	Stream_Free(answer, TRUE);
	Stream_Free(encrypted, TRUE);
	return rc;
}

/** The client only returns what a KDC sends, not any text that was encrypted with the key. */
WINPR_ATTR_NODISCARD
static BOOL test_other_content(krb5_context krb, Bytes sealedTgt)
{
	static char text[] = "this is not the reply of a KDC";
	BOOL rc = FALSE;
	wStream* answer = nullptr;
	const krb5_data plain = { .length = sizeof(text), .data = text };
	wStream* encrypted = encrypt_with_tgt(krb, KRB5_KEYUSAGE_TGS_REP_ENCPART_SESSKEY, plain);

	CHECK(encrypted);
	answer = unpack_reply(krb, sealedTgt, KRB5_KEYUSAGE_TGS_REP_ENCPART_SESSKEY,
	                      (Bytes){ Stream_Buffer(encrypted), Stream_GetPosition(encrypted) });
	CHECK(answer);
	CHECK(!contains(answer, (const BYTE*)text, sizeof(text)));
	rc = TRUE;
out:
	Stream_Free(answer, TRUE);
	Stream_Free(encrypted, TRUE);
	return rc;
}

/** With its own authenticator, the server could get a ticket whose key it can read. */
WINPR_ATTR_NODISCARD
static BOOL test_auth_data(krb5_context krb, Bytes sealedTgt)
{
	static const char text[] = "some authorization data";
	const Bytes plain = { text, sizeof(text) };
	const Bytes ownKey = { newKey, sizeof(newKey) };
	BOOL rc = FALSE;
	wStream* allowed = build_auth_data(krb, sealedTgt, KRB5_KEYUSAGE_TGS_REQ_AD_SESSKEY, plain);
	wStream* refused = build_auth_data(krb, sealedTgt, KRB5_KEYUSAGE_TGS_REQ_AUTH, plain);
	wStream* own = build_auth_data(krb, ownKey, KRB5_KEYUSAGE_TGS_REQ_AUTH, plain);

	CHECK(allowed && refused && own);
	CHECK(Stream_GetPosition(allowed) == Stream_GetPosition(own));
	CHECK(Stream_GetPosition(refused) + sizeof(text) < Stream_GetPosition(allowed));
	CHECK(read_uint32(allowed, STATUS_OFFSET) == 0);
	CHECK(is_failure(refused));
	rc = TRUE;
out:
	Stream_Free(allowed, TRUE);
	Stream_Free(refused, TRUE);
	Stream_Free(own, TRUE);
	return rc;
}

/** A key that somebody else sealed, or the server changed */
WINPR_ATTR_NODISCARD
static BOOL test_changed_key(krb5_context krb, Bytes sealedTgt)
{
	BOOL rc = FALSE;
	BYTE changed[256] = WINPR_C_ARRAY_INIT;
	wStream* answer = nullptr;
	wStream* packed = nullptr;
	wStream* encrypted =
	    kdc_reply(krb, "cifs/files.example.com@EXAMPLE.COM", KRB5_PADATA_PAC_OPTIONS);

	CHECK(encrypted && (sealedTgt.length <= sizeof(changed)));
	memcpy(changed, sealedTgt.data, sealedTgt.length);
	changed[sealedTgt.length - 1] ^= 1;
	answer = unpack_reply(krb, (Bytes){ changed, sealedTgt.length },
	                      KRB5_KEYUSAGE_TGS_REP_ENCPART_SESSKEY,
	                      (Bytes){ Stream_Buffer(encrypted), Stream_GetPosition(encrypted) });
	CHECK(answer);
	CHECK(!contains(answer, newKey, sizeof(newKey)));
	/* the server learns why, in a code of the protocol */
	CHECK(read_uint32(answer, STATUS_OFFSET) == 0);
	CHECK(read_uint32(answer, STATUS_OFFSET + 8) == KRB_AP_ERR_BAD_INTEGRITY);

	packed = pack_ap_reply(krb, (Bytes){ changed, sealedTgt.length },
	                       (Bytes){ Stream_Buffer(encrypted), Stream_GetPosition(encrypted) });
	CHECK(packed);
	CHECK(is_failure(packed));
	rc = TRUE;
out:
	Stream_Free(packed, TRUE);
	Stream_Free(answer, TRUE);
	Stream_Free(encrypted, TRUE);
	return rc;
}

/** @return what the client encrypted in its answer, nullptr if it can't be decrypted */
WINPR_ATTR_NODISCARD
static krb5_authenticator* find_authenticator(krb5_context krb, const wStream* answer)
{
	krb5_keyblock key = { .enctype = ENCTYPE, .length = KEY_LENGTH, .contents = tgtKey };
	krb5_authenticator* result = nullptr;
	WinPrAsn1_OctetString ndr = WINPR_C_ARRAY_INIT;
	if (!get_ndr(answer, &ndr))
		return nullptr;

	for (size_t i = 0; (i < ndr.len) && !result; i++)
	{
		WinPrAsn1Decoder outer = WinPrAsn1Decoder_init();
		WinPrAsn1Decoder inner = WinPrAsn1Decoder_init();
		WinPrAsn1_INTEGER type = 0;
		WinPrAsn1_OctetString cipher = WINPR_C_ARRAY_INIT;
		BOOL error = FALSE;
		WinPrAsn1Decoder_InitMem(&outer, WINPR_ASN1_DER, &ndr.data[i], ndr.len - i);
		if ((ndr.data[i] != 0x30) || !WinPrAsn1DecReadSequence(&outer, &inner) ||
		    !WinPrAsn1DecReadContextualInteger(&inner, 0, &error, &type) ||
		    !WinPrAsn1DecReadContextualOctetString(&inner, 2, &error, &cipher, FALSE))
			continue;

		const krb5_enc_data enc = { .enctype = ENCTYPE,
			                        .ciphertext = { .length = (unsigned int)cipher.len,
			                                        .data = (char*)cipher.data } };
		krb5_data plain = { .length = (unsigned int)cipher.len, .data = malloc(cipher.len) };
		if (plain.data &&
		    !krb5_c_decrypt(krb, &key, KRB5_KEYUSAGE_TGS_REQ_AUTH, nullptr, &enc, &plain) &&
		    decode_krb5_authenticator(&plain, &result))
			result = nullptr;
		free(plain.data);
	}
	return result;
}

/** With its own subkey in the authenticator, the server could read the reply of the KDC. */
WINPR_ATTR_NODISCARD
static BOOL test_subkey(krb5_context krb, Bytes sealedTgt)
{
	BOOL rc = FALSE;
	krb5_authenticator* authenticator = nullptr;
	wStream* answer = create_authenticator(krb, sealedTgt, (Bytes){ newKey, sizeof(newKey) });

	CHECK(answer);
	CHECK(read_uint32(answer, STATUS_OFFSET) == 0);
	authenticator = find_authenticator(krb, answer);
	CHECK(authenticator);
	CHECK(authenticator->seq_number == 4711);
	CHECK(!authenticator->subkey);
	rc = TRUE;
out:
	krb5_free_authenticator(krb, authenticator);
	Stream_Free(answer, TRUE);
	return rc;
}

/** A DC can add the password hashes of the user to a reply. */
WINPR_ATTR_NODISCARD
static BOOL test_key_list(krb5_context krb, Bytes sealedTgt)
{
	BOOL rc = FALSE;
	wStream* answer = nullptr;
	wStream* encrypted = kdc_reply(krb, "cifs/files.example.com@EXAMPLE.COM", KERB_KEY_LIST_REP);

	CHECK(encrypted);
	answer = unpack_reply(krb, sealedTgt, KRB5_KEYUSAGE_TGS_REP_ENCPART_SESSKEY,
	                      (Bytes){ Stream_Buffer(encrypted), Stream_GetPosition(encrypted) });
	CHECK(answer);
	CHECK(!find_reply(answer));
	rc = TRUE;
out:
	Stream_Free(answer, TRUE);
	Stream_Free(encrypted, TRUE);
	return rc;
}

/** For a user-to-user ticket, the KDC encrypts the ticket itself with the key. */
WINPR_ATTR_NODISCARD
static BOOL test_other_usage(krb5_context krb, Bytes sealedTgt)
{
	static char text[] = "a user-to-user ticket";
	BOOL rc = FALSE;
	wStream* answer = nullptr;
	const krb5_data plain = { .length = sizeof(text), .data = text };
	wStream* encrypted = encrypt_with_tgt(krb, KRB5_KEYUSAGE_KDC_REP_TICKET, plain);

	CHECK(encrypted);
	answer = unpack_reply(krb, sealedTgt, KRB5_KEYUSAGE_KDC_REP_TICKET,
	                      (Bytes){ Stream_Buffer(encrypted), Stream_GetPosition(encrypted) });
	CHECK(is_failure(answer));
	CHECK(!contains(answer, (const BYTE*)text, sizeof(text)));
	rc = TRUE;
out:
	Stream_Free(answer, TRUE);
	Stream_Free(encrypted, TRUE);
	return rc;
}

int TestRdpearKerbSealed(int argc, char* argv[])
{
	WINPR_UNUSED(argc);
	WINPR_UNUSED(argv);

	static const struct
	{
		const char* service;
		BOOL isSealed;
	} tickets[] = {
		/* the server needs these keys for its own connections */
		{ "cifs/files.example.com@EXAMPLE.COM", FALSE },
		{ "HTTP/www.example.com@EXAMPLE.COM", FALSE },
		{ "somebody@EXAMPLE.COM", FALSE },
		{ "hans15@EXAMPLE.COM", FALSE },
		{ "MSSQLSvc/db-1.example.com:1433@EXAMPLE.COM", FALSE },
		/* with these it could go on without the client */
		{ "krbtgt/EXAMPLE.COM@EXAMPLE.COM", TRUE },
		{ "krbtgt/OTHER.EXAMPLE.COM@EXAMPLE.COM", TRUE },
		{ "KrbTgt/EXAMPLE.COM@EXAMPLE.COM", TRUE },
		{ "krbtgt@EXAMPLE.COM", TRUE },
		{ "EXAMPLE\\\\krbtgt@EXAMPLE.COM", TRUE },
		{ "krbtgt\\@example.com@EXAMPLE.COM", TRUE },
		{ "kadmin/changepw@EXAMPLE.COM", TRUE },
		{ "S-1-5-21-1-2-3-502@EXAMPLE.COM", TRUE },
		{ "OTHERDOMAIN$@EXAMPLE.COM", TRUE },
		/* Windows may take these for krbtgt */
		{ "krbtg\xc5\xa5@EXAMPLE.COM", TRUE },          /* t with caron */
		{ "\xef\xbd\x8brbtgt@EXAMPLE.COM", TRUE },      /* wide k */
		{ "k\xcc\x81rbtgt@EXAMPLE.COM", TRUE },         /* k and a combining accent */
		{ "k\x01rbtgt/EXAMPLE.COM@EXAMPLE.COM", TRUE }, /* a control character */
		{ "krb-tgt@EXAMPLE.COM", TRUE },
	};

	int rc = -1;
	krb5_context krb = nullptr;
	SecBuffer sealed = WINPR_C_ARRAY_INIT;
	if (krb5_init_context(&krb) != 0)
		return -1;

	CHECK(winpr_krb_rguard_key_seal(ENCTYPE, tgtKey, sizeof(tgtKey), &sealed));
	const Bytes sealedTgt = { sealed.pvBuffer, sealed.cbBuffer };

	for (size_t i = 0; i < ARRAYSIZE(tickets); i++)
		CHECK(test_ticket(krb, sealedTgt, tickets[i].service, tickets[i].isSealed));
	CHECK(test_other_content(krb, sealedTgt));
	CHECK(test_auth_data(krb, sealedTgt));
	CHECK(test_changed_key(krb, sealedTgt));
	CHECK(test_subkey(krb, sealedTgt));
	CHECK(test_key_list(krb, sealedTgt));
	CHECK(test_other_usage(krb, sealedTgt));
	rc = 0;
out:
	sspi_SecBufferFree(&sealed);
	krb5_free_context(krb);
	return rc;
}
