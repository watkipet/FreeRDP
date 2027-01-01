/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * macOS client: what a session tells the user interface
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
#include <memory>
#include <string>
#include <vector>

#include "Types.hpp"

namespace mac
{
	class FrameMailbox;

	/**
	 * What a Session tells the user interface.
	 *
	 * The threads of the connection call these functions, some of them with locks held. So an
	 * implementation only passes the message on to the main thread and returns. It may call the
	 * functions of Session, which don't wait either.
	 */
	class SessionObserver
	{
	  public:
		SessionObserver() = default;
		virtual ~SessionObserver() = default;
		SessionObserver(const SessionObserver&) = delete;
		SessionObserver(SessionObserver&&) = delete;
		SessionObserver& operator=(const SessionObserver&) = delete;
		SessionObserver& operator=(SessionObserver&&) = delete;

		/* --- connection --- */

		virtual void connected() = 0;
		virtual void reconnecting() = 0;
		/** The last message of a session. @param error empty if the user or the server ended it */
		virtual void ended(const std::string& error) = 0;

		/* Questions: the connection waits until the answer is called, on any thread. */
		using CredentialReply = std::function<void(bool accepted, const Credentials&)>;
		virtual void askCredentials(const CredentialQuestion& question, CredentialReply reply) = 0;
		using CertificateReply = std::function<void(CertificateAnswer)>;
		virtual void askCertificate(const CertificateQuestion& question,
		                            CertificateReply reply) = 0;
		using MessageReply = std::function<void(bool accepted)>;
		virtual void askMessage(const std::string& title, const std::string& text,
		                        bool needsConsent, MessageReply reply) = 0;
		/** The questions are pointless now, the user cancelled the connection. */
		virtual void questionsCancelled() = 0;

		/* --- the desktop --- */

		/** The desktop is hidden while the windows of RemoteApp are shown. */
		virtual void desktopVisible(bool visible) = 0;
		virtual void desktopResized(uint32_t width, uint32_t height, double scale) = 0;
		virtual void desktopFrame(std::shared_ptr<FrameMailbox> frames) = 0;

		/* --- the windows of RemoteApp --- */

		/** A window is new or changed. */
		virtual void windowChanged(const WindowInfo& window) = 0;
		virtual void windowClosed(uint64_t id) = 0;
		virtual void windowFrame(uint64_t id, std::shared_ptr<FrameMailbox> frames) = 0;
		virtual void windowIcon(uint64_t id, std::shared_ptr<const Image> icon) = 0;
		/** The user drags the window or an edge of it; report the end with endLocalMove(). */
		virtual void windowMoveBegan(const WindowInfo& window, MoveKind kind,
		                             const Point& grab) = 0;
		virtual void windowMoveCancelled(uint64_t id) = 0;
		virtual void windowsOrdered(const std::vector<uint64_t>& idsFromTop) = 0;
		virtual void windowActivated(uint64_t id) = 0;

		/* --- the rest --- */

		virtual void cursorChanged(const Cursor& cursor) = 0;
		virtual void beep() = 0;
		/** The user copied something on the server. */
		virtual void clipboardReceived(ClipboardKind kind, std::string data) = 0;
		/** The user pastes on the server. Without data, reply with an empty string. */
		using ClipboardReply = std::function<void(std::string data)>;
		virtual void clipboardWanted(ClipboardKind kind, ClipboardReply reply) = 0;
	};
} // namespace mac
