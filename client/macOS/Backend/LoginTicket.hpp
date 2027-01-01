/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * macOS client: the Kerberos ticket of the user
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

#include <optional>
#include <string>

namespace mac
{
	/** Whom macOS signed in to a domain */
	struct LoginTicket
	{
		std::string user;
		std::string realm;
		/** where the Kerberos library of FreeRDP finds it */
		std::string cache;
	};

	/** The ticket of the user, if the domain gives out one for remote desktops on this host with it.
	 *  Asks the domain, so it can take a while. LoginTicketKerberos.cpp or LoginTicketNone.cpp,
	 *  depending on whether FreeRDP is built with Kerberos. */
	[[nodiscard]] std::optional<LoginTicket> findLoginTicket(const std::string& host);

	/** Whether the user still has a ticket. Does not ask the domain. */
	[[nodiscard]] bool hasLoginTicket();
}
