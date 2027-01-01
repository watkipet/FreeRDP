/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * macOS client: signing in without a password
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

#include "TicketSignIn.hpp"

#include <strings.h>

#include <freerdp/channels/rdpear.h>
#include <freerdp/error.h>
#include <freerdp/freerdp.h>
#include <freerdp/log.h>
#include <winpr/winsock.h>

#define TAG CLIENT_TAG("macos.kerberos")

namespace mac
{
	namespace
	{
		std::string text(const rdpSettings* settings, FreeRDP_Settings_Keys_String key)
		{
			const char* value = freerdp_settings_get_string(settings, key);
			return value ? value : "";
		}

		bool isSame(const std::string& a, const std::string& b)
		{
			return strcasecmp(a.c_str(), b.c_str()) == 0;
		}

		/** Kerberos knows servers by name only. */
		bool isAddress(const std::string& host)
		{
			in6_addr address = {};
			return (inet_pton(AF_INET, host.c_str(), &address) == 1) ||
			       (host.find(':') != std::string::npos);
		}
	}

	TicketSignIn::TicketSignIn(rdpSettings* settings, Find find, Agree agree)
	    : _settings(settings), _find(std::move(find)), _agree(std::move(agree))
	{
	}

	bool TicketSignIn::isWanted() const
	{
		const auto isOn = [this](FreeRDP_Settings_Keys_Bool key)
		{ return freerdp_settings_get_bool(_settings, key) == TRUE; };
		const std::string host = text(_settings, FreeRDP_ServerHostname);
		return !host.empty() && !isAddress(host) && isOn(FreeRDP_NlaSecurity) &&
		       isOn(FreeRDP_Authentication) && !isOn(FreeRDP_DisableCredentialsDelegation) &&
		       /* The user chose another way to sign in. */
		       text(_settings, FreeRDP_Password).empty() &&
		       text(_settings, FreeRDP_PasswordHash).empty() &&
		       text(_settings, FreeRDP_AuthenticationPackageList).empty() &&
		       text(_settings, FreeRDP_KerberosCache).empty() && !isOn(FreeRDP_SmartcardLogon) &&
		       !isOn(FreeRDP_RemoteCredentialGuard) && !isOn(FreeRDP_RestrictedAdminModeRequired) &&
		       !isOn(FreeRDP_ConsoleSession) && !isOn(FreeRDP_VmConnectMode) &&
		       /* The gateway needs a password anyway. */
		       !isOn(FreeRDP_GatewayEnabled);
	}

	bool TicketSignIn::isSameUser(const LoginTicket& ticket) const
	{
		std::string user = text(_settings, FreeRDP_Username);
		std::string domain = text(_settings, FreeRDP_Domain);
		if (user.empty())
			return true;
		const size_t at = user.rfind('@');
		if (domain.empty() && (at != std::string::npos))
		{
			domain = user.substr(at + 1);
			user.resize(at);
		}
		return isSame(user, ticket.user) &&
		       (domain.empty() || isSame(domain, ticket.realm) ||
		        isSame(domain, ticket.realm.substr(0, ticket.realm.find('.'))));
	}

	bool TicketSignIn::begin()
	{
		if (_isActive || !isWanted())
			return _isActive;
		const std::string host = text(_settings, FreeRDP_ServerHostname);
		const auto ticket = _find(host);
		if (!ticket || !isSameUser(*ticket) || !_agree(host, *ticket))
			return false;

		const auto isOn = [this](FreeRDP_Settings_Keys_Bool key)
		{ return freerdp_settings_get_bool(_settings, key) == TRUE; };
		_saved = { isOn(FreeRDP_RdpSecurity),
			       isOn(FreeRDP_TlsSecurity),
			       isOn(FreeRDP_NlaSecurity),
			       isOn(FreeRDP_ExtSecurity),
			       isOn(FreeRDP_AadSecurity),
			       isOn(FreeRDP_RdstlsSecurity),
			       text(_settings, FreeRDP_Username),
			       text(_settings, FreeRDP_Domain),
			       freerdp_settings_get_string(_settings, FreeRDP_Username) != nullptr,
			       freerdp_settings_get_string(_settings, FreeRDP_Domain) != nullptr };
		_isActive = true;
		if (!apply(*ticket))
		{
			(void)giveUp();
			return false;
		}
		WLog_INFO(TAG, "signing in with the Kerberos ticket of this Mac");
		return true;
	}

	bool TicketSignIn::apply(const LoginTicket& ticket)
	{
		return freerdp_settings_set_string(_settings, FreeRDP_Username, ticket.user.c_str()) &&
		       freerdp_settings_set_string(_settings, FreeRDP_Domain, ticket.realm.c_str()) &&
		       freerdp_settings_set_string(_settings, FreeRDP_KerberosCache, ticket.cache.c_str()) &&
		       /* Kerberos only, with the key that belongs to the name of the server */
		       freerdp_settings_set_string(_settings, FreeRDP_AuthenticationPackageList,
		                                   "none,kerberos") &&
		       freerdp_settings_set_bool(_settings, FreeRDP_RemoteCredentialGuard, TRUE) &&
		       freerdp_settings_set_bool(_settings, FreeRDP_NlaSecurity, TRUE) &&
		       freerdp_settings_set_bool(_settings, FreeRDP_ExtSecurity, FALSE) &&
		       freerdp_settings_set_bool(_settings, FreeRDP_TlsSecurity, FALSE) &&
		       freerdp_settings_set_bool(_settings, FreeRDP_RdpSecurity, FALSE) &&
		       freerdp_settings_set_bool(_settings, FreeRDP_AadSecurity, FALSE) &&
		       freerdp_settings_set_bool(_settings, FreeRDP_RdstlsSecurity, FALSE);
	}

	bool TicketSignIn::giveUp()
	{
		if (!_isActive)
			return true;
		_isActive = false;
		(void)freerdp_dynamic_channel_collection_del(_settings, RDPEAR_CHANNEL_NAME);
		/* The certificate first: a password must never go to a server that nobody checked. */
		return freerdp_settings_set_string(_settings, FreeRDP_AcceptedCert, nullptr) &&
		       freerdp_settings_set_uint32(_settings, FreeRDP_AcceptedCertLength, 0) &&
		       freerdp_settings_set_bool(_settings, FreeRDP_RemoteCredentialGuard, FALSE) &&
		       freerdp_settings_set_string(_settings, FreeRDP_AuthenticationPackageList, nullptr) &&
		       freerdp_settings_set_string(_settings, FreeRDP_KerberosCache, nullptr) &&
		       freerdp_settings_set_string(_settings, FreeRDP_Username,
		                                   _saved.hasUser ? _saved.user.c_str() : nullptr) &&
		       freerdp_settings_set_string(_settings, FreeRDP_Domain,
		                                   _saved.hasDomain ? _saved.domain.c_str() : nullptr) &&
		       freerdp_settings_set_bool(_settings, FreeRDP_NlaSecurity, _saved.nla) &&
		       freerdp_settings_set_bool(_settings, FreeRDP_ExtSecurity, _saved.ext) &&
		       freerdp_settings_set_bool(_settings, FreeRDP_TlsSecurity, _saved.tls) &&
		       freerdp_settings_set_bool(_settings, FreeRDP_RdpSecurity, _saved.rdp) &&
		       freerdp_settings_set_bool(_settings, FreeRDP_AadSecurity, _saved.aad) &&
		       freerdp_settings_set_bool(_settings, FreeRDP_RdstlsSecurity, _saved.rdstls);
	}

	bool TicketSignIn::isPasswordWorthTrying(UINT32 error) const
	{
		/* It succeeds without a session. */
		if (freerdp_settings_get_bool(_settings, FreeRDP_AuthenticationOnly))
			return false;
		/* The server accepted the ticket and sent the client to another one. */
		if (freerdp_settings_get_uint32(_settings, FreeRDP_RedirectionFlags) != 0)
			return false;
		switch (error)
		{
			case FREERDP_ERROR_SUCCESS:
			case FREERDP_ERROR_SECURITY_NEGO_CONNECT_FAILED:
			case FREERDP_ERROR_CONNECT_TRANSPORT_FAILED:
			case FREERDP_ERROR_AUTHENTICATION_FAILED:
			case FREERDP_ERROR_CONNECT_LOGON_FAILURE:
			case FREERDP_ERROR_CONNECT_ACCESS_DENIED:
			case FREERDP_ERROR_CONNECT_ACCOUNT_RESTRICTION:
			case FREERDP_ERROR_CONNECT_NO_OR_MISSING_CREDENTIALS:
			case FREERDP_ERROR_CONNECT_KDC_UNREACHABLE:
				return true;
			default:
				return false;
		}
	}

	bool TicketSignIn::vouchesForCertificate(DWORD flags) const
	{
		constexpr DWORD others =
		    VERIFY_CERT_FLAG_GATEWAY | VERIFY_CERT_FLAG_HTTP | VERIFY_CERT_FLAG_REDIRECT;
		return _isActive && ((flags & others) == 0);
	}
}
