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

#include "TrustedServers.hpp"

#include <CoreFoundation/CoreFoundation.h>

namespace mac
{
	namespace
	{
		const CFStringRef key = CFSTR("TicketServers");

		/** Released with the scope */
		template <typename T> struct Owned
		{
			T value;
			explicit Owned(T v) : value(v) {}
			~Owned()
			{
				if (value)
					CFRelease(value);
			}
			Owned(const Owned&) = delete;
			Owned& operator=(const Owned&) = delete;
		};

		CFStringRef copyName(const std::string& host)
		{
			CFMutableStringRef name = CFStringCreateMutable(nullptr, 0);
			if (name)
			{
				CFStringAppendCString(name, host.c_str(), kCFStringEncodingUTF8);
				CFStringLowercase(name, nullptr);
			}
			return name;
		}

		bool isList(CFPropertyListRef value)
		{
			return value && (CFGetTypeID(value) == CFArrayGetTypeID());
		}

		CFPropertyListRef copyList()
		{
			return CFPreferencesCopyAppValue(key, kCFPreferencesCurrentApplication);
		}

		bool contains(CFPropertyListRef list, CFStringRef name)
		{
			if (!isList(list) || !name)
				return false;
			const auto array = static_cast<CFArrayRef>(list);
			return CFArrayContainsValue(array, CFRangeMake(0, CFArrayGetCount(array)), name);
		}
	}

	bool TrustedServers::contains(const std::string& host)
	{
		const Owned<CFStringRef> name(copyName(host));
		const Owned<CFPropertyListRef> list(copyList());
		return mac::contains(list.value, name.value);
	}

	void TrustedServers::add(const std::string& host)
	{
		const Owned<CFStringRef> name(copyName(host));
		const Owned<CFPropertyListRef> old(copyList());
		if (!name.value || mac::contains(old.value, name.value))
			return;
		const Owned<CFMutableArrayRef> list(
		    isList(old.value)
		        ? CFArrayCreateMutableCopy(nullptr, 0, static_cast<CFArrayRef>(old.value))
		        : CFArrayCreateMutable(nullptr, 0, &kCFTypeArrayCallBacks));
		if (!list.value)
			return;
		CFArrayAppendValue(list.value, name.value);
		CFPreferencesSetAppValue(key, list.value, kCFPreferencesCurrentApplication);
		(void)CFPreferencesAppSynchronize(kCFPreferencesCurrentApplication);
	}
}
