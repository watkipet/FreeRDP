/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * macOS client: keys and wheels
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

#include <array>
#include <cstdint>
#include <set>
#include <vector>

namespace mac
{
	struct KeyEvent
	{
		uint32_t scancode = 0; /**< with KBDEXT */
		bool down = false;
		bool repeat = false;

		bool operator==(const KeyEvent& other) const
		{
			return (scancode == other.scancode) && (down == other.down) && (repeat == other.repeat);
		}
	};

	using KeyEvents = std::vector<KeyEvent>;

	/**
	 * Turns the keys of a Mac into those of a PC keyboard.
	 *
	 * Option is Alt. Command is the Windows key, but not at once: the menu of the client uses it
	 * for shortcuts such as Command-C, and a Windows key that goes down and up opens the start
	 * menu. So it is held back until another key follows or until it is released.
	 */
	class Keyboard
	{
	  public:
		/** @param isIso the keyboard has a key between the left shift key and Z */
		[[nodiscard]] KeyEvents key(uint16_t keyCode, bool down, bool repeat, bool isIso);
		/** @param flags the modifier flags of an event with the bits that tell left from right */
		[[nodiscard]] KeyEvents modifiers(uint64_t flags);
		/** Command and a key stand for Control and that key. */
		[[nodiscard]] KeyEvents controlShortcut(uint16_t keyCode);
		/** The client lost the keyboard: nothing stays pressed on the server. */
		[[nodiscard]] KeyEvents releaseAll();

		[[nodiscard]] bool isCapsLockOn() const
		{
			return _capsLock;
		}

	  private:
		struct Command
		{
			bool isDown = false;
			bool isSent = false;
			bool isUsed = false;
		};

		void sendCommands(KeyEvents& events);
		void updateCommand(Command& command, uint32_t scancode, bool down, KeyEvents& events);

		std::set<uint32_t> _keys;      /**< pressed, without modifiers */
		std::set<uint32_t> _modifiers; /**< pressed, without Command */
		std::array<Command, 2> _commands;
		bool _capsLock = false;
	};

	/** Collects the movement of a wheel or a trackpad into wheel events. */
	class Wheel
	{
	  public:
		/** @param isPrecise the delta is in points, otherwise in lines
		 *  @return the low 9 bits of the flags of the events to send, without the kind of wheel */
		[[nodiscard]] std::vector<uint16_t> scroll(double delta, bool isPrecise);

	  private:
		double _rest = 0;
	};
} // namespace mac
