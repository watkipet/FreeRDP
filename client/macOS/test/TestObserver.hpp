/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * macOS client: an observer for tests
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

#include <map>

#include "../Backend/Frame.hpp"
#include "../Backend/SessionObserver.hpp"

/** Remembers what a user interface would be told. */
class TestObserver : public mac::SessionObserver
{
  public:
	void connected() override
	{
	}
	void reconnecting() override
	{
	}
	void ended(const std::string& /*error*/) override
	{
	}
	void askCredentials(const mac::CredentialQuestion& /*question*/, CredentialReply reply) override
	{
		reply(false, {});
	}
	void askCertificate(const mac::CertificateQuestion& /*question*/,
	                    CertificateReply reply) override
	{
		reply(mac::CertificateAnswer::Reject);
	}
	void askMessage(const std::string& /*title*/, const std::string& /*text*/,
	                bool /*needsConsent*/, MessageReply reply) override
	{
		reply(false);
	}
	void questionsCancelled() override
	{
	}
	void desktopVisible(bool visible) override
	{
		isDesktopVisible = visible;
	}
	void desktopResized(uint32_t /*width*/, uint32_t /*height*/, double /*scale*/) override
	{
	}
	void desktopFrame(std::shared_ptr<mac::FrameMailbox> frames) override
	{
		desktop = frames->take();
	}
	void windowChanged(const mac::WindowInfo& window) override
	{
		windows[window.id] = window;
	}
	void windowClosed(uint64_t id) override
	{
		windows.erase(id);
		pictures.erase(id);
	}
	void windowFrame(uint64_t id, std::shared_ptr<mac::FrameMailbox> frames) override
	{
		pictures[id] = frames->take();
		frameCount++;
	}
	void windowIcon(uint64_t /*id*/, std::shared_ptr<const mac::Image> newIcon) override
	{
		icon = std::move(newIcon);
	}
	void windowMoveBegan(const mac::WindowInfo& /*window*/, mac::MoveKind kind,
	                     const mac::Point& newGrab) override
	{
		moveKind = kind;
		grab = newGrab;
	}
	void windowMoveCancelled(uint64_t /*id*/) override
	{
	}
	void windowsOrdered(const std::vector<uint64_t>& idsFromTop) override
	{
		order = idsFromTop;
	}
	void windowActivated(uint64_t id) override
	{
		activated = id;
	}
	void cursorChanged(const mac::Cursor& /*cursor*/) override
	{
	}
	void beep() override
	{
	}
	void clipboardReceived(mac::ClipboardKind kind, std::string data) override
	{
		receivedKind = kind;
		received = std::move(data);
	}
	void clipboardWanted(mac::ClipboardKind /*kind*/, ClipboardReply reply) override
	{
		reply(clipboard);
	}

	bool isDesktopVisible = false;
	std::map<uint64_t, mac::WindowInfo> windows;
	std::map<uint64_t, std::shared_ptr<mac::Frame>> pictures;
	std::shared_ptr<mac::Frame> desktop;
	int frameCount = 0;
	std::shared_ptr<const mac::Image> icon;
	mac::MoveKind moveKind = mac::MoveKind::Left;
	mac::Point grab;
	std::vector<uint64_t> order;
	uint64_t activated = 0;
	mac::ClipboardKind receivedKind = mac::ClipboardKind::Text;
	std::string received;
	std::string clipboard;
};
