/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * macOS client: servers that may have the ticket of the user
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

#include <string>

namespace mac
{
	/** The servers the user agreed to sign in to with the Kerberos ticket, in the preferences of the
	 *  application */
	class TrustedServers
	{
	  public:
		[[nodiscard]] static bool contains(const std::string& host);
		static void add(const std::string& host);
	};
}
