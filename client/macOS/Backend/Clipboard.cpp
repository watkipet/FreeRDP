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

#include "Clipboard.hpp"

#include <freerdp/log.h>
#include <freerdp/settings_types.h>
#include <winpr/user.h>

#define TAG CLIENT_TAG("macos.cliprdr")

namespace mac
{
	namespace
	{
		std::optional<ClipboardKind> toKind(UINT32 formatId)
		{
			switch (formatId)
			{
				case CF_TEXT:
				case CF_OEMTEXT:
				case CF_UNICODETEXT:
					return ClipboardKind::Text;
				case CF_DIB:
				case CF_DIBV5:
					return ClipboardKind::Image;
				default:
					return std::nullopt;
			}
		}
	} // namespace

	Clipboard::Clipboard(SessionObserver& observer)
	    : _observer(observer), _converter(ClipboardCreate()),
	      _utf8Format(ClipboardRegisterFormat(_converter, "UTF8_STRING")),
	      _bmpFormat(ClipboardRegisterFormat(_converter, "image/bmp"))
	{
	}

	Clipboard::~Clipboard()
	{
		{
			const std::lock_guard<std::mutex> lock(*_selfMutex);
			*_self = nullptr;
		}
		detach();
		ClipboardDestroy(_converter);
	}

	void Clipboard::attach(CliprdrClientContext* channel, UINT32 featureMask)
	{
		const std::lock_guard<std::recursive_mutex> lock(_mutex);
		_channel = channel;
		_featureMask = featureMask;
		_requested.clear();
		channel->custom = this;
		channel->MonitorReady = monitorReady;
		channel->ServerCapabilities = serverCapabilities;
		channel->ServerFormatList = serverFormatList;
		channel->ServerFormatListResponse = serverFormatListResponse;
		channel->ServerFormatDataRequest = serverFormatDataRequest;
		channel->ServerFormatDataResponse = serverFormatDataResponse;
	}

	void Clipboard::detach()
	{
		const std::lock_guard<std::recursive_mutex> lock(_mutex);
		if (_channel)
			_channel->custom = nullptr;
		_channel = nullptr;
		_isReady = false;
	}

	UINT32 Clipboard::localFormat(ClipboardKind kind) const
	{
		return (kind == ClipboardKind::Text) ? _utf8Format : _bmpFormat;
	}

	std::string Clipboard::convert(UINT32 from, UINT32 to, const void* data, size_t size)
	{
		std::string result;
		if ((size == 0) || (size > UINT32_MAX))
			return result;
		ClipboardLock(_converter);
		if (ClipboardEmpty(_converter) &&
		    ClipboardSetData(_converter, from, data, static_cast<UINT32>(size)))
		{
			UINT32 length = 0;
			auto* converted = static_cast<char*>(ClipboardGetData(_converter, to, &length));
			if (converted)
				result.assign(converted, length);
			free(converted);
		}
		ClipboardUnlock(_converter);
		return result;
	}

	/* --- from here to the server -------------------------------------------------------------- */

	void Clipboard::localChanged(bool hasText, bool hasImage)
	{
		const std::lock_guard<std::recursive_mutex> lock(_mutex);
		_hasText = hasText;
		_hasImage = hasImage;
		if (_isReady && (sendFormats() != CHANNEL_RC_OK))
			WLog_WARN(TAG, "could not send the list of formats");
	}

	UINT Clipboard::sendFormats()
	{
		CLIPRDR_FORMAT formats[2] = {};
		UINT32 count = 0;
		if ((_featureMask & CLIPRDR_FLAG_LOCAL_TO_REMOTE) != 0)
		{
			if (_hasText)
				formats[count++].formatId = CF_UNICODETEXT;
			if (_hasImage)
				formats[count++].formatId = CF_DIB;
		}

		CLIPRDR_FORMAT_LIST list = {};
		list.common.msgType = CB_FORMAT_LIST;
		list.numFormats = count;
		list.formats = formats;
		return _channel->ClientFormatList(_channel, &list);
	}

	UINT Clipboard::monitorReady(CliprdrClientContext* channel,
	                             const CLIPRDR_MONITOR_READY* /*ready*/)
	{
		auto* self = static_cast<Clipboard*>(channel->custom);
		if (!self)
			return CHANNEL_RC_OK;
		const std::lock_guard<std::recursive_mutex> lock(self->_mutex);

		CLIPRDR_GENERAL_CAPABILITY_SET general = {};
		general.capabilitySetType = CB_CAPSTYPE_GENERAL;
		general.capabilitySetLength = CB_CAPSTYPE_GENERAL_LEN;
		general.version = CB_CAPS_VERSION_2;
		general.generalFlags = CB_USE_LONG_FORMAT_NAMES;
		CLIPRDR_CAPABILITIES capabilities = {};
		capabilities.cCapabilitiesSets = 1;
		capabilities.capabilitySets = reinterpret_cast<CLIPRDR_CAPABILITY_SET*>(&general);
		const UINT rc = channel->ClientCapabilities(channel, &capabilities);
		if (rc != CHANNEL_RC_OK)
			return rc;
		self->_isReady = true;
		return self->sendFormats();
	}

	UINT Clipboard::serverCapabilities(CliprdrClientContext* /*channel*/,
	                                   const CLIPRDR_CAPABILITIES* /*capabilities*/)
	{
		return CHANNEL_RC_OK;
	}

	UINT Clipboard::serverFormatListResponse(CliprdrClientContext* /*channel*/,
	                                         const CLIPRDR_FORMAT_LIST_RESPONSE* response)
	{
		if ((response->common.msgFlags & CB_RESPONSE_FAIL) != 0)
			WLog_WARN(TAG, "the server refused the list of formats");
		return CHANNEL_RC_OK;
	}

	UINT Clipboard::serverFormatDataRequest(CliprdrClientContext* channel,
	                                        const CLIPRDR_FORMAT_DATA_REQUEST* request)
	{
		auto* self = static_cast<Clipboard*>(channel->custom);
		if (!self)
			return CHANNEL_RC_OK;

		const UINT32 formatId = request->requestedFormatId;
		const auto kind = toKind(formatId);
		if (!kind || ((self->_featureMask & CLIPRDR_FLAG_LOCAL_TO_REMOTE) == 0))
		{
			self->sendData({});
			return CHANNEL_RC_OK;
		}

		self->_observer.clipboardWanted(
		    *kind,
		    [weak = self->_self, mutex = self->_selfMutex, formatId,
		     kind = *kind](const std::string& data)
		    {
			    const std::lock_guard<std::mutex> lock(*mutex);
			    if (auto* self = *weak)
				    self->sendData(
				        self->convert(self->localFormat(kind), formatId, data.data(), data.size()));
		    });
		return CHANNEL_RC_OK;
	}

	void Clipboard::sendData(const std::string& data)
	{
		const std::lock_guard<std::recursive_mutex> lock(_mutex);
		if (!_channel)
			return;
		CLIPRDR_FORMAT_DATA_RESPONSE response = {};
		response.common.msgType = CB_FORMAT_DATA_RESPONSE;
		response.common.msgFlags = data.empty() ? CB_RESPONSE_FAIL : CB_RESPONSE_OK;
		response.common.dataLen = static_cast<UINT32>(data.size());
		response.requestedFormatData =
		    data.empty() ? nullptr : reinterpret_cast<const BYTE*>(data.data());
		if (_channel->ClientFormatDataResponse(_channel, &response) != CHANNEL_RC_OK)
			WLog_WARN(TAG, "could not send the content of the clipboard");
	}

	/* --- from the server ---------------------------------------------------------------------- */

	UINT Clipboard::serverFormatList(CliprdrClientContext* channel, const CLIPRDR_FORMAT_LIST* list)
	{
		auto* self = static_cast<Clipboard*>(channel->custom);
		if (!self)
			return CHANNEL_RC_OK;
		const std::lock_guard<std::recursive_mutex> lock(self->_mutex);

		CLIPRDR_FORMAT_LIST_RESPONSE response = {};
		response.common.msgType = CB_FORMAT_LIST_RESPONSE;
		response.common.msgFlags = CB_RESPONSE_OK;
		const UINT rc = channel->ClientFormatListResponse(channel, &response);
		if ((rc != CHANNEL_RC_OK) || ((self->_featureMask & CLIPRDR_FLAG_REMOTE_TO_LOCAL) == 0))
			return rc;

		/* Programs often add a picture of the text, so prefer text. */
		UINT32 wanted = 0;
		for (UINT32 i = 0; i < list->numFormats; i++)
		{
			const UINT32 id = list->formats[i].formatId;
			if (id == CF_UNICODETEXT)
				wanted = id;
			else if ((wanted == 0) && ((id == CF_DIB) || (id == CF_DIBV5)))
				wanted = id;
		}
		if (wanted == 0)
			return CHANNEL_RC_OK;

		CLIPRDR_FORMAT_DATA_REQUEST request = {};
		request.common.msgType = CB_FORMAT_DATA_REQUEST;
		request.requestedFormatId = wanted;
		self->_requested.push_back(wanted);
		return channel->ClientFormatDataRequest(channel, &request);
	}

	UINT Clipboard::serverFormatDataResponse(CliprdrClientContext* channel,
	                                         const CLIPRDR_FORMAT_DATA_RESPONSE* response)
	{
		auto* self = static_cast<Clipboard*>(channel->custom);
		if (!self)
			return CHANNEL_RC_OK;
		const std::lock_guard<std::recursive_mutex> lock(self->_mutex);

		/* The answers come in the order of the requests. Only the last one is still of interest. */
		if (self->_requested.empty())
			return CHANNEL_RC_OK;
		const UINT32 formatId = self->_requested.front();
		self->_requested.pop_front();
		if (!self->_requested.empty())
			return CHANNEL_RC_OK;
		const auto kind = toKind(formatId);
		if (!kind || ((response->common.msgFlags & CB_RESPONSE_FAIL) != 0))
			return CHANNEL_RC_OK;

		std::string data = self->convert(formatId, self->localFormat(*kind),
		                                 response->requestedFormatData, response->common.dataLen);
		if (*kind == ClipboardKind::Text)
		{
			while (!data.empty() && (data.back() == '\0'))
				data.pop_back();
		}
		if (!data.empty())
			self->_observer.clipboardReceived(*kind, std::move(data));
		return CHANNEL_RC_OK;
	}
} // namespace mac
