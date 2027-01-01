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

#pragma once

#include <functional>
#include <optional>
#include <string>

#include <freerdp/settings.h>
#include <winpr/wtypes.h>

#include "LoginTicket.hpp"

namespace mac
{
	/** Signs in with the Kerberos ticket the user got when signing in to the Mac.
	 *
	 *  The server gets neither a password nor the key of the ticket (Remote Credential Guard), but the
	 *  client answers its Kerberos requests. It can act for the user during the connection, and with
	 *  the tickets it got for other services until these expire, so the user has to trust it. The
	 *  server has to allow this, so be ready to give up and ask for a password.
	 *
	 *  This also replaces the question about the certificate. Only the right server can read the ticket,
	 *  and it confirms the key of its certificate with it before it gets anything else. That holds only
	 *  as long as nothing but Kerberos is allowed, which is what the settings here are about. */
	class TicketSignIn
	{
	  public:
		using Find = std::function<std::optional<LoginTicket>(const std::string& host)>;

		/** Whether the user trusts this server with the ticket */
		using Agree = std::function<bool(const std::string& host, const LoginTicket& ticket)>;

		TicketSignIn(rdpSettings* settings, Find find, Agree agree);

		/** Changes the settings if there is a ticket, and the user wants nothing else.
		 *  @return whether it did */
		bool begin();

		/** Restores the settings, and forgets the certificate that was only good for the ticket. */
		[[nodiscard]] bool giveUp();

		/** Whether a password can help after this error of freerdp_connect() */
		[[nodiscard]] bool isPasswordWorthTrying(UINT32 error) const;

		[[nodiscard]] bool isActive() const { return _isActive; }

		/** @param flags those of the question, VERIFY_CERT_FLAG_... */
		[[nodiscard]] bool vouchesForCertificate(DWORD flags) const;

	  private:
		[[nodiscard]] bool isWanted() const;
		[[nodiscard]] bool isSameUser(const LoginTicket& ticket) const;
		[[nodiscard]] bool apply(const LoginTicket& ticket);

		struct Saved
		{
			bool rdp, tls, nla, ext, aad, rdstls;
			std::string user, domain;
			bool hasUser, hasDomain;
		};

		rdpSettings* _settings;
		Find _find;
		Agree _agree;
		bool _isActive = false;
		Saved _saved = {};
	};
}
