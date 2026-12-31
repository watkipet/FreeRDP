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

#include "LoginTicket.hpp"

#include <cstdlib>
#include <mutex>

#include <CoreFoundation/CoreFoundation.h>
#include <GSS/GSS.h>

#include <freerdp/log.h>

#define TAG CLIENT_TAG("macos.kerberos")

namespace mac
{
	namespace
	{
		/** The Kerberos library of FreeRDP reads no settings of macOS. The file in the application comes
		 *  first: the name of the server must not depend on DNS, because it is what tells the right
		 *  server from a wrong one. */
		void useConfiguration()
		{
			CFBundleRef bundle = CFBundleGetMainBundle();
			CFURLRef url = bundle ? CFBundleCopyResourceURL(bundle, CFSTR("krb5"), CFSTR("conf"), nullptr)
			                      : nullptr;
			if (!url)
				return;
			char path[PATH_MAX] = {};
			const bool isPath = CFURLGetFileSystemRepresentation(
			    url, true, reinterpret_cast<UInt8*>(path), sizeof(path));
			CFRelease(url);
			if (!isPath)
				return;
			const char* others = getenv("KRB5_CONFIG");
			const std::string files =
			    std::string(path) + ":" + (others ? others : "/etc/krb5.conf");
			(void)setenv("KRB5_CONFIG", files.c_str(), 1);
		}

		std::string nameOf(gss_cred_id_t credential)
		{
			OM_uint32 minor = 0;
			gss_name_t name = GSS_C_NO_NAME;
			if (gss_inquire_cred(&minor, credential, &name, nullptr, nullptr, nullptr) !=
			    GSS_S_COMPLETE)
				return {};
			gss_buffer_desc text = GSS_C_EMPTY_BUFFER;
			std::string result;
			if (gss_display_name(&minor, name, &text, nullptr) == GSS_S_COMPLETE)
				result.assign(static_cast<const char*>(text.value), text.length);
			(void)gss_release_buffer(&minor, &text);
			(void)gss_release_name(&minor, &name);
			return result;
		}

		bool canReach(gss_cred_id_t credential, const std::string& host)
		{
			OM_uint32 minor = 0;
			std::string service = "TERMSRV@" + host;
			gss_buffer_desc text = { service.size(), service.data() };
			gss_name_t target = GSS_C_NO_NAME;
			if (gss_import_name(&minor, &text, GSS_C_NT_HOSTBASED_SERVICE, &target) != GSS_S_COMPLETE)
				return false;
			/* The first message of a sign-in needs the ticket. Nobody gets it. */
			gss_ctx_id_t context = GSS_C_NO_CONTEXT;
			gss_buffer_desc message = GSS_C_EMPTY_BUFFER;
			const OM_uint32 major = gss_init_sec_context(
			    &minor, credential, &context, target, GSS_KRB5_MECHANISM, GSS_C_MUTUAL_FLAG, 0,
			    GSS_C_NO_CHANNEL_BINDINGS, GSS_C_NO_BUFFER, nullptr, &message, nullptr, nullptr);
			(void)gss_release_buffer(&minor, &message);
			if (context != GSS_C_NO_CONTEXT)
				(void)gss_delete_sec_context(&minor, &context, GSS_C_NO_BUFFER);
			(void)gss_release_name(&minor, &target);
			return !GSS_ERROR(major);
		}
	}

	std::optional<LoginTicket> findLoginTicket(const std::string& host)
	{
		static std::once_flag isConfigured;
		std::call_once(isConfigured, useConfiguration);

		OM_uint32 minor = 0;
		gss_cred_id_t credential = GSS_C_NO_CREDENTIAL;
		gss_OID_set_desc mechanisms = { 1, GSS_KRB5_MECHANISM };
		if (gss_acquire_cred(&minor, GSS_C_NO_NAME, GSS_C_INDEFINITE, &mechanisms, GSS_C_INITIATE,
		                     &credential, nullptr, nullptr) != GSS_S_COMPLETE)
			return {};
		const std::string name = nameOf(credential);
		const bool isUsable = canReach(credential, host);
		(void)gss_release_cred(&minor, &credential);

		const size_t at = name.rfind('@');
		if (!isUsable || (at == std::string::npos) || (at == 0) || (at + 1 == name.size()))
		{
			WLog_DBG(TAG, "no Kerberos ticket for %s", host.c_str());
			return {};
		}
		return LoginTicket{ name.substr(0, at), name.substr(at + 1), "API:" };
	}
}
