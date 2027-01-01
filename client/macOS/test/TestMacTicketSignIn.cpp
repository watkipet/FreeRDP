/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * macOS client: test of signing in without a password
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

#include <string>

#include <freerdp/error.h>
#include <freerdp/freerdp.h>
#include <freerdp/settings.h>

#include "../Backend/TicketSignIn.hpp"
#include "../../rail/test/check.hpp"

using namespace mac;

static int searches = 0;

static std::optional<LoginTicket> findTicket(const std::string& host)
{
	searches++;
	if (host != "server.example.com")
		return {};
	return LoginTicket{ "Jane", "EXAMPLE.COM", "API:" };
}

static int questions = 0;
static bool isAgreed = true;

static bool agree(const std::string& host, const LoginTicket& ticket)
{
	questions++;
	CHECK(host == "server.example.com");
	CHECK(ticket.user == "Jane");
	return isAgreed;
}

struct Settings
{
	rdpSettings* s = freerdp_settings_new(0);
	Settings() { set(FreeRDP_ServerHostname, "server.example.com"); }
	~Settings() { freerdp_settings_free(s); }
	Settings(const Settings&) = delete;
	Settings& operator=(const Settings&) = delete;

	void set(FreeRDP_Settings_Keys_String key, const char* value)
	{
		CHECK(freerdp_settings_set_string(s, key, value));
	}
	void set(FreeRDP_Settings_Keys_Bool key, bool value)
	{
		CHECK(freerdp_settings_set_bool(s, key, value));
	}
	std::string text(FreeRDP_Settings_Keys_String key) const
	{
		const char* value = freerdp_settings_get_string(s, key);
		return value ? value : "";
	}
	bool isOn(FreeRDP_Settings_Keys_Bool key) const { return freerdp_settings_get_bool(s, key); }
};

/** Whether the ticket is used after a change of the settings */
template <typename Change> static bool isUsed(Change change)
{
	Settings settings;
	change(settings);
	TicketSignIn ticket(settings.s, findTicket, agree);
	const bool result = ticket.begin();
	CHECK(result == ticket.isActive());
	CHECK(result == settings.isOn(FreeRDP_RemoteCredentialGuard));
	return result;
}

static void testWhen()
{
	CHECK(isUsed([](Settings&) {}));
	CHECK(!isUsed([](Settings& s) { s.set(FreeRDP_ServerHostname, "other.example.com"); }));

	/* the same person, or another one */
	CHECK(isUsed([](Settings& s) { s.set(FreeRDP_Username, "jane"); }));
	CHECK(isUsed([](Settings& s) { s.set(FreeRDP_Username, "jane@example.com"); }));
	CHECK(isUsed(
	    [](Settings& s)
	    {
		    s.set(FreeRDP_Username, "jane");
		    s.set(FreeRDP_Domain, "EXAMPLE");
	    }));
	CHECK(!isUsed([](Settings& s) { s.set(FreeRDP_Username, "admin"); }));
	CHECK(!isUsed([](Settings& s) { s.set(FreeRDP_Username, "jane@other.com"); }));
	CHECK(!isUsed(
	    [](Settings& s)
	    {
		    s.set(FreeRDP_Username, "jane");
		    s.set(FreeRDP_Domain, "SERVER");
	    }));

	/* The user wants something else: do not even look for a ticket. */
	searches = 0;
	CHECK(!isUsed([](Settings& s) { s.set(FreeRDP_Password, "secret"); }));
	CHECK(!isUsed([](Settings& s) { s.set(FreeRDP_AuthenticationPackageList, "ntlm"); }));
	CHECK(!isUsed([](Settings& s) { s.set(FreeRDP_NlaSecurity, false); }));
	CHECK(!isUsed([](Settings& s) { s.set(FreeRDP_SmartcardLogon, true); }));
	CHECK(!isUsed([](Settings& s) { s.set(FreeRDP_RestrictedAdminModeRequired, true); }));
	CHECK(!isUsed([](Settings& s) { s.set(FreeRDP_GatewayEnabled, true); }));
	CHECK(!isUsed([](Settings& s) { s.set(FreeRDP_ServerHostname, "192.0.2.1"); }));
	CHECK(!isUsed([](Settings& s) { s.set(FreeRDP_ServerHostname, "2001:db8::1"); }));
	CHECK(!isUsed([](Settings& s) { s.set(FreeRDP_Authentication, false); }));
	CHECK(!isUsed([](Settings& s) { s.set(FreeRDP_DisableCredentialsDelegation, true); }));
	CHECK(searches == 0);

	/* Only ask if the ticket is of any use, and respect the answer. */
	questions = 0;
	CHECK(!isUsed([](Settings& s) { s.set(FreeRDP_Username, "admin"); }));
	CHECK(questions == 0);
	isAgreed = false;
	CHECK(!isUsed([](Settings&) {}));
	CHECK(questions == 1);
	isAgreed = true;
}

/** The certificate is only trusted because these settings leave nothing but Kerberos. */
static void testNothingElseIsAllowed()
{
	Settings settings;
	settings.set(FreeRDP_RdpSecurity, true);
	settings.set(FreeRDP_ExtSecurity, true);
	TicketSignIn ticket(settings.s, findTicket, agree);
	CHECK(!ticket.vouchesForCertificate(VERIFY_CERT_FLAG_NONE));
	CHECK(ticket.begin());

	CHECK(settings.isOn(FreeRDP_NlaSecurity));
	for (const auto key : { FreeRDP_RdpSecurity, FreeRDP_TlsSecurity, FreeRDP_ExtSecurity,
	                        FreeRDP_AadSecurity, FreeRDP_RdstlsSecurity })
		CHECK(!settings.isOn(key));
	CHECK(settings.text(FreeRDP_AuthenticationPackageList) == "none,kerberos");
	CHECK(settings.text(FreeRDP_Username) == "Jane");
	CHECK(settings.text(FreeRDP_Domain) == "EXAMPLE.COM");

	CHECK(ticket.vouchesForCertificate(VERIFY_CERT_FLAG_NONE));
	CHECK(ticket.vouchesForCertificate(VERIFY_CERT_FLAG_MISMATCH | VERIFY_CERT_FLAG_CHANGED));
	CHECK(!ticket.vouchesForCertificate(VERIFY_CERT_FLAG_GATEWAY));
	CHECK(!ticket.vouchesForCertificate(VERIFY_CERT_FLAG_HTTP));
	CHECK(!ticket.vouchesForCertificate(VERIFY_CERT_FLAG_REDIRECT));
}

/** A password must not go to a server whose certificate nobody checked. */
static void testGivingUp()
{
	Settings settings;
	settings.set(FreeRDP_Username, "jane");
	settings.set(FreeRDP_Domain, "EXAMPLE");
	settings.set(FreeRDP_RdpSecurity, true);
	settings.set(FreeRDP_ExtSecurity, true);
	settings.set(FreeRDP_AadSecurity, true);
	settings.set(FreeRDP_RdstlsSecurity, true);
	rdpSettings* before = freerdp_settings_clone(settings.s);
	CHECK(before);
	TicketSignIn ticket(settings.s, findTicket, agree);
	CHECK(ticket.begin());
	/* as crypto/tls.c does with the answer */
	settings.set(FreeRDP_AcceptedCert, "certificate");
	CHECK(freerdp_settings_set_uint32(settings.s, FreeRDP_AcceptedCertLength, 11));

	CHECK(ticket.giveUp());
	CHECK(!ticket.isActive());
	CHECK(!ticket.vouchesForCertificate(VERIFY_CERT_FLAG_NONE));
	CHECK(settings.text(FreeRDP_AcceptedCert).empty());
	CHECK(freerdp_settings_get_uint32(settings.s, FreeRDP_AcceptedCertLength) == 0);
	CHECK(!settings.isOn(FreeRDP_RemoteCredentialGuard));
	CHECK(settings.text(FreeRDP_AuthenticationPackageList).empty());
	CHECK(settings.text(FreeRDP_KerberosCache).empty());
	CHECK(settings.text(FreeRDP_Username) == "jane");
	CHECK(settings.text(FreeRDP_Domain) == "EXAMPLE");
	for (const auto key : { FreeRDP_RdpSecurity, FreeRDP_TlsSecurity, FreeRDP_NlaSecurity,
	                        FreeRDP_ExtSecurity, FreeRDP_AadSecurity, FreeRDP_RdstlsSecurity })
		CHECK(settings.isOn(key) == static_cast<bool>(freerdp_settings_get_bool(before, key)));
	freerdp_settings_free(before);
}

static void testPassword()
{
	Settings settings;
	TicketSignIn ticket(settings.s, findTicket, agree);
	CHECK(ticket.begin());
	CHECK(ticket.isPasswordWorthTrying(FREERDP_ERROR_SECURITY_NEGO_CONNECT_FAILED));
	CHECK(ticket.isPasswordWorthTrying(FREERDP_ERROR_CONNECT_LOGON_FAILURE));
	CHECK(!ticket.isPasswordWorthTrying(FREERDP_ERROR_CONNECT_CANCELLED));
	CHECK(!ticket.isPasswordWorthTrying(FREERDP_ERROR_DNS_NAME_NOT_FOUND));
	CHECK(!ticket.isPasswordWorthTrying(FREERDP_ERROR_CONNECT_FAILED));
	CHECK(!ticket.isPasswordWorthTrying(FREERDP_ERROR_CONNECT_ACCOUNT_LOCKED_OUT));

	settings.set(FreeRDP_AuthenticationOnly, true);
	CHECK(!ticket.isPasswordWorthTrying(FREERDP_ERROR_CONNECT_LOGON_FAILURE));
	settings.set(FreeRDP_AuthenticationOnly, false);
	CHECK(freerdp_settings_set_uint32(settings.s, FreeRDP_RedirectionFlags, 1));
	CHECK(!ticket.isPasswordWorthTrying(FREERDP_ERROR_CONNECT_LOGON_FAILURE));
}

int main()
{
	testWhen();
	testNothingElseIsAllowed();
	testGivingUp();
	testPassword();
	return 0;
}
