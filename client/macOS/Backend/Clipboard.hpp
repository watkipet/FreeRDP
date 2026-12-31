/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * macOS client: the shared clipboard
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

#include <mutex>
#include <optional>
#include <string>

#include <freerdp/client/cliprdr.h>
#include <deque>

#include <winpr/clipboard.h>

#include "SessionObserver.hpp"

namespace mac
{
	/** Shares text and pictures with the clipboard of the server. */
	class Clipboard
	{
	  public:
		explicit Clipboard(SessionObserver& observer);
		~Clipboard();
		Clipboard(const Clipboard&) = delete;
		Clipboard(Clipboard&&) = delete;
		Clipboard& operator=(const Clipboard&) = delete;
		Clipboard& operator=(Clipboard&&) = delete;

		/** The channel is open. @param featureMask CLIPRDR_FLAG_* */
		void attach(CliprdrClientContext* channel, UINT32 featureMask);
		void detach();

		/** The user copied something on this computer. */
		void localChanged(bool hasText, bool hasImage);

	  private:
		static UINT monitorReady(CliprdrClientContext* channel, const CLIPRDR_MONITOR_READY* ready);
		static UINT serverCapabilities(CliprdrClientContext* channel,
		                               const CLIPRDR_CAPABILITIES* capabilities);
		static UINT serverFormatList(CliprdrClientContext* channel,
		                             const CLIPRDR_FORMAT_LIST* list);
		static UINT serverFormatListResponse(CliprdrClientContext* channel,
		                                     const CLIPRDR_FORMAT_LIST_RESPONSE* response);
		static UINT serverFormatDataRequest(CliprdrClientContext* channel,
		                                    const CLIPRDR_FORMAT_DATA_REQUEST* request);
		static UINT serverFormatDataResponse(CliprdrClientContext* channel,
		                                     const CLIPRDR_FORMAT_DATA_RESPONSE* response);

		UINT sendFormats();
		void sendData(const std::string& data);
		[[nodiscard]] std::string convert(UINT32 from, UINT32 to, const void* data, size_t size);
		[[nodiscard]] UINT32 localFormat(ClipboardKind kind) const;

		SessionObserver& _observer;
		std::recursive_mutex _mutex;
		CliprdrClientContext* _channel = nullptr;
		wClipboard* _converter;
		UINT32 _utf8Format;
		UINT32 _bmpFormat;
		UINT32 _featureMask = 0;
		bool _isReady = false;
		bool _hasText = false;
		bool _hasImage = false;
		std::deque<UINT32> _requested; /**< formats the server has not sent yet */

		/** The user interface may answer after the connection is gone. */
		std::shared_ptr<Clipboard*> _self = std::make_shared<Clipboard*>(this);
		std::shared_ptr<std::mutex> _selfMutex = std::make_shared<std::mutex>();
	};
} // namespace mac
