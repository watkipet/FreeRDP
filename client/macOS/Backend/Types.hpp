/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * macOS client: what backend and user interface exchange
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

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

/* What the backend and the user interface exchange. Neither FreeRDP nor Apple types in here, so
 * that both sides can include it. */

namespace mac
{
	/** In points of the global coordinate system of macOS: the origin is the lower left corner of
	 * the main screen and y grows upwards. */
	struct Point
	{
		double x = 0;
		double y = 0;
	};

	struct Size
	{
		double width = 0;
		double height = 0;
	};

	struct Rect
	{
		double x = 0;
		double y = 0;
		double width = 0;
		double height = 0;
	};

	struct Screen
	{
		Rect frame;
		Rect visibleFrame; /**< without menu bar and Dock */
	};

	enum class WindowState
	{
		Hidden,
		Normal,
		Minimized,
		Maximized
	};

	/** How a remote window looks at one moment. The user interface always gets the whole state. */
	struct WindowInfo
	{
		uint64_t id = 0;
		std::string title;
		Rect frame;
		/** Changes when the server, not the user, moved or resized the window. */
		uint64_t frameRevision = 0;
		WindowState state = WindowState::Hidden;
		bool isPopup = false; /**< a menu, tooltip, ...: never gets the keyboard */
		bool isTopmost = false;
		bool isResizable = false;
		bool hasLimits = false;
		Size minimum;
		Size maximum;
	};

	/** The values are RAIL_WMSZ_* */
	enum class MoveKind : uint16_t
	{
		Left = 1,
		Right,
		Top,
		TopLeft,
		TopRight,
		Bottom,
		BottomLeft,
		BottomRight,
		Move,
		KeyboardMove,
		KeyboardSize
	};

	/** 32 bit B G R A in memory, premultiplied, top row first. */
	struct Image
	{
		uint32_t width = 0;
		uint32_t height = 0;
		std::vector<uint8_t> bgra;
	};

	struct Cursor
	{
		enum class Kind
		{
			Default,
			Hidden,
			Custom
		};
		Kind kind = Kind::Default;
		std::shared_ptr<const Image> image;
		Point hotSpot; /**< in points, from the upper left corner */
		Size size;     /**< in points */
	};

	struct Credentials
	{
		std::string user;
		std::string domain;
		std::string password;
	};

	struct CredentialQuestion
	{
		enum class Kind
		{
			Account,
			Gateway,
			Pin
		};
		Kind kind = Kind::Account;
		std::string host;
		Credentials suggested;
	};

	struct CertificateQuestion
	{
		std::string host;
		uint16_t port = 0;
		std::string commonName;
		std::string subject;
		std::string issuer;
		std::string fingerprint;
		bool isGateway = false;
		bool isMismatch = false;    /**< the name does not match the host */
		bool isChanged = false;     /**< another certificate was accepted before */
		std::string oldFingerprint; /**< of that one */
	};

	/** The values are what FreeRDP expects from VerifyCertificateEx. */
	enum class CertificateAnswer : uint32_t
	{
		Reject = 0,
		Always = 1,
		Once = 2
	};

	enum class ClipboardKind
	{
		Text, /**< UTF-8 with LF */
		Image /**< a BMP file */
	};

	enum class MouseButton
	{
		Left,
		Right,
		Middle,
		Back,
		Forward
	};

	struct ConnectionRequest
	{
		/** The same as for xfreerdp, with the name of the program first. */
		std::vector<std::string> arguments;
		/* These are not arguments because every character has to get through and because the
		 * password must not be visible to others. */
		std::string password;
		std::string remoteAppProgram;
		std::string remoteAppArguments;
	};
} // namespace mac
