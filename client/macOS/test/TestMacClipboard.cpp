/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * macOS client: test of the shared clipboard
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

#include <freerdp/settings_types.h>
#include <winpr/user.h>

#include "../Backend/Clipboard.hpp"
#include "../../rail/test/check.hpp"
#include "TestObserver.hpp"

using namespace mac;

static std::vector<UINT32> formats;
static UINT32 requested = 0;
static std::string response;
static bool failed = false;

static CliprdrClientContext makeChannel()
{
	CliprdrClientContext channel = {};
	channel.ClientCapabilities = [](CliprdrClientContext*, const CLIPRDR_CAPABILITIES*) -> UINT
	{ return CHANNEL_RC_OK; };
	channel.ClientFormatList = [](CliprdrClientContext*, const CLIPRDR_FORMAT_LIST* list) -> UINT
	{
		formats.clear();
		for (UINT32 i = 0; i < list->numFormats; i++)
			formats.push_back(list->formats[i].formatId);
		return CHANNEL_RC_OK;
	};
	channel.ClientFormatListResponse = [](CliprdrClientContext*,
	                                      const CLIPRDR_FORMAT_LIST_RESPONSE*) -> UINT
	{ return CHANNEL_RC_OK; };
	channel.ClientFormatDataRequest = [](CliprdrClientContext*,
	                                     const CLIPRDR_FORMAT_DATA_REQUEST* request) -> UINT
	{
		requested = request->requestedFormatId;
		return CHANNEL_RC_OK;
	};
	channel.ClientFormatDataResponse = [](CliprdrClientContext*,
	                                      const CLIPRDR_FORMAT_DATA_RESPONSE* r) -> UINT
	{
		failed = (r->common.msgFlags & CB_RESPONSE_FAIL) != 0;
		response.assign(reinterpret_cast<const char*>(r->requestedFormatData),
		                failed ? 0 : r->common.dataLen);
		return CHANNEL_RC_OK;
	};
	return channel;
}

static void ask(CliprdrClientContext& channel, UINT32 formatId)
{
	CLIPRDR_FORMAT_DATA_REQUEST request = {};
	request.requestedFormatId = formatId;
	CHECK(channel.ServerFormatDataRequest(&channel, &request) == CHANNEL_RC_OK);
}

static void offer(CliprdrClientContext& channel, std::vector<UINT32> ids)
{
	std::vector<CLIPRDR_FORMAT> list;
	for (const UINT32 id : ids)
		list.push_back({ id, nullptr });
	CLIPRDR_FORMAT_LIST message = {};
	message.numFormats = static_cast<UINT32>(list.size());
	message.formats = list.data();
	CHECK(channel.ServerFormatList(&channel, &message) == CHANNEL_RC_OK);
}

static void answer(CliprdrClientContext& channel, const std::string& data)
{
	CLIPRDR_FORMAT_DATA_RESPONSE message = {};
	message.common.msgFlags = CB_RESPONSE_OK;
	message.common.dataLen = static_cast<UINT32>(data.size());
	message.requestedFormatData = reinterpret_cast<const BYTE*>(data.data());
	CHECK(channel.ServerFormatDataResponse(&channel, &message) == CHANNEL_RC_OK);
}

template <size_t N> static std::string utf16(const char16_t (&text)[N])
{
	return std::string(reinterpret_cast<const char*>(text), N * 2);
}

/** A picture of 2 x 1 pixels */
static std::string bmp()
{
	const unsigned char data[] = { 'B', 'M', 62, 0, 0, 0, 0, 0, 0, 0, 54, 0, 0,  0, 40, 0,
		                           0,   0,   2,  0, 0, 0, 1, 0, 0, 0, 1,  0, 32, 0, 0,  0,
		                           0,   0,   8,  0, 0, 0, 0, 0, 0, 0, 0,  0, 0,  0, 0,  0,
		                           0,   0,   0,  0, 0, 0, 1, 2, 3, 0, 4,  5, 6,  0 };
	return std::string(reinterpret_cast<const char*>(data), sizeof(data));
}

int main()
{
	TestObserver observer;
	CliprdrClientContext channel = makeChannel();
	Clipboard clipboard(observer);
	clipboard.localChanged(true, false); /* before there is a channel */
	clipboard.attach(&channel, CLIPRDR_FLAG_LOCAL_TO_REMOTE | CLIPRDR_FLAG_REMOTE_TO_LOCAL);
	const CLIPRDR_MONITOR_READY ready = {};
	CHECK(channel.MonitorReady(&channel, &ready) == CHANNEL_RC_OK);
	CHECK(formats == std::vector<UINT32>{ CF_UNICODETEXT });

	/* text to the server, with its line ends */
	observer.clipboard = "Gr\xc3\xbc\xc3\x9f"
	                     "e\nzwei";
	ask(channel, CF_UNICODETEXT);
	CHECK(!failed);
	CHECK(response == utf16(u"Gr\u00fc\u00dfe\r\nzwei"));

	/* a format nobody offered */
	ask(channel, CF_METAFILEPICT);
	CHECK(failed);
	observer.clipboard.clear();
	ask(channel, CF_UNICODETEXT);
	CHECK(failed);

	/* text from the server, although there is a picture as well */
	offer(channel, { CF_DIB, CF_UNICODETEXT });
	CHECK(requested == CF_UNICODETEXT);
	answer(channel, utf16(u"a\r\n\u20ac"));
	CHECK(observer.receivedKind == ClipboardKind::Text);
	CHECK(observer.received == "a\n\xe2\x82\xac");

	/* a picture there and back */
	clipboard.localChanged(false, true);
	CHECK(formats == std::vector<UINT32>{ CF_DIB });
	observer.clipboard = bmp();
	ask(channel, CF_DIB);
	CHECK(!failed);
	CHECK(response == bmp().substr(14));
	offer(channel, { CF_DIB });
	CHECK(requested == CF_DIB);
	answer(channel, response);
	CHECK(observer.receivedKind == ClipboardKind::Image);
	CHECK(observer.received == bmp());

	/* two copies in a row: the first one is out of date before it arrives */
	observer.received.clear();
	offer(channel, { CF_UNICODETEXT });
	offer(channel, { CF_DIB });
	answer(channel, utf16(u"old"));
	CHECK(observer.received.empty());
	answer(channel, response);
	CHECK(observer.receivedKind == ClipboardKind::Image);
	CHECK(observer.received == bmp());

	/* one direction only */
	requested = 0;
	clipboard.attach(&channel, CLIPRDR_FLAG_LOCAL_TO_REMOTE);
	offer(channel, { CF_UNICODETEXT });
	CHECK(requested == 0);
	clipboard.attach(&channel, CLIPRDR_FLAG_REMOTE_TO_LOCAL);
	clipboard.localChanged(true, true);
	CHECK(formats.empty());
	ask(channel, CF_UNICODETEXT);
	CHECK(failed);
	return 0;
}
