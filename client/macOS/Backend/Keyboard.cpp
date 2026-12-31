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

#include "Keyboard.hpp"

#include <algorithm>
#include <cmath>

#include <freerdp/input.h>
#include <freerdp/scancode.h>
#include <winpr/input.h>

namespace mac
{
	namespace
	{
		/* From IOKit/hidsystem/IOLLEvent.h, that header needs C and Objective-C types */
		constexpr uint64_t flagCapsLock = 0x00010000;
		constexpr uint64_t flagCommand = 0x00100000;
		constexpr uint64_t flagLeftCommand = 0x00000008;
		constexpr uint64_t flagRightCommand = 0x00000010;

		struct Modifier
		{
			uint64_t any;
			uint64_t left;
			uint64_t right;
			uint32_t leftScancode;
			uint32_t rightScancode;
		};
		constexpr Modifier modifierKeys[] = {
			{ 0x00020000, 0x00000002, 0x00000004, RDP_SCANCODE_LSHIFT, RDP_SCANCODE_RSHIFT },
			{ 0x00040000, 0x00000001, 0x00002000, RDP_SCANCODE_LCONTROL, RDP_SCANCODE_RCONTROL },
			{ 0x00080000, 0x00000020, 0x00000040, RDP_SCANCODE_LMENU, RDP_SCANCODE_RMENU }
		};

		uint32_t toScancode(uint16_t keyCode, bool isIso)
		{
			/* Keyboards with the ISO layout report these two the other way around. */
			if (isIso && (keyCode == APPLE_VK_ISO_Section))
				keyCode = APPLE_VK_ANSI_Grave;
			else if (isIso && (keyCode == APPLE_VK_ANSI_Grave))
				keyCode = APPLE_VK_ISO_Section;

			/* It has the place of Num Lock, but the number pad of a Mac always types numbers. */
			if (keyCode == APPLE_VK_ANSI_KeypadClear)
				return 0;

			const DWORD vk = GetVirtualKeyCodeFromKeycode(keyCode, WINPR_KEYCODE_TYPE_APPLE);
			if ((vk == 0) || (vk == VK_NONE))
				return 0;
			return GetVirtualScanCodeFromVirtualKeyCode(vk, WINPR_KBD_TYPE_IBM_ENHANCED);
		}

		/** Which of the two keys are down; events without the bits for a side mean the left one. */
		std::pair<bool, bool> sides(uint64_t flags, uint64_t any, uint64_t left, uint64_t right)
		{
			if ((flags & any) == 0)
				return { false, false };
			if ((flags & (left | right)) == 0)
				return { true, false };
			return { (flags & left) != 0, (flags & right) != 0 };
		}
	} // namespace

	KeyEvents Keyboard::key(uint16_t keyCode, bool down, bool repeat, bool isIso)
	{
		KeyEvents events;
		const uint32_t scancode = toScancode(keyCode, isIso);
		if (scancode == 0)
			return events;

		if (down)
		{
			sendCommands(events);
			_keys.insert(scancode);
			events.push_back({ scancode, true, repeat });
		}
		else if (_keys.erase(scancode) > 0)
			events.push_back({ scancode, false });
		return events;
	}

	void Keyboard::sendCommands(KeyEvents& events)
	{
		const uint32_t scancodes[] = { RDP_SCANCODE_LWIN, RDP_SCANCODE_RWIN };
		for (size_t i = 0; i < _commands.size(); i++)
		{
			if (!_commands[i].isDown || _commands[i].isSent)
				continue;
			_commands[i].isSent = true;
			events.push_back({ scancodes[i], true });
		}
	}

	void Keyboard::updateCommand(Command& command, uint32_t scancode, bool down, KeyEvents& events)
	{
		if (down == command.isDown)
			return;
		if (down)
		{
			command = { true, false, false };
			return;
		}

		/* macOS does not report the release of a key while Command is down. */
		for (const uint32_t key : _keys)
			events.push_back({ key, false });
		_keys.clear();

		if (!command.isSent && !command.isUsed)
			events.push_back({ scancode, true });
		if (command.isSent || !command.isUsed)
			events.push_back({ scancode, false });
		command = {};
	}

	KeyEvents Keyboard::modifiers(uint64_t flags)
	{
		KeyEvents events;

		const auto update = [&](uint32_t scancode, bool down)
		{
			const bool wasDown = _modifiers.count(scancode) > 0;
			if (down == wasDown)
				return;
			if (down)
				_modifiers.insert(scancode);
			else
				_modifiers.erase(scancode);
			events.push_back({ scancode, down });
		};
		for (const auto& modifier : modifierKeys)
		{
			const auto [left, right] = sides(flags, modifier.any, modifier.left, modifier.right);
			update(modifier.leftScancode, left);
			update(modifier.rightScancode, right);
		}

		const auto [left, right] = sides(flags, flagCommand, flagLeftCommand, flagRightCommand);
		updateCommand(_commands[0], RDP_SCANCODE_LWIN, left, events);
		updateCommand(_commands[1], RDP_SCANCODE_RWIN, right, events);

		const bool capsLock = (flags & flagCapsLock) != 0;
		if (capsLock != _capsLock)
		{
			_capsLock = capsLock;
			events.push_back({ RDP_SCANCODE_CAPSLOCK, true });
			events.push_back({ RDP_SCANCODE_CAPSLOCK, false });
		}
		return events;
	}

	KeyEvents Keyboard::controlShortcut(uint16_t keyCode)
	{
		KeyEvents events;
		const uint32_t scancodes[] = { RDP_SCANCODE_LWIN, RDP_SCANCODE_RWIN };
		for (size_t i = 0; i < _commands.size(); i++)
		{
			if (_commands[i].isSent)
				events.push_back({ scancodes[i], false });
			_commands[i].isSent = false;
			_commands[i].isUsed = _commands[i].isDown;
		}

		const uint32_t scancode = toScancode(keyCode, false);
		if (scancode == 0)
			return events;

		/* Shift or Option may belong to the shortcut of the menu, but not to that of the server.
		 * Control goes down first and up last: Alt alone would open the menu of a program. */
		const auto isControl = [](uint32_t key)
		{ return (key == RDP_SCANCODE_LCONTROL) || (key == RDP_SCANCODE_RCONTROL); };
		const bool hasControl = std::any_of(_modifiers.begin(), _modifiers.end(), isControl);
		const auto others = [&](bool down)
		{
			for (const uint32_t key : _modifiers)
			{
				if (!isControl(key))
					events.push_back({ key, down });
			}
		};
		if (!hasControl)
			events.push_back({ RDP_SCANCODE_LCONTROL, true });
		others(false);
		events.push_back({ scancode, true });
		events.push_back({ scancode, false });
		others(true);
		if (!hasControl)
			events.push_back({ RDP_SCANCODE_LCONTROL, false });
		return events;
	}

	KeyEvents Keyboard::releaseAll()
	{
		KeyEvents events;
		for (const uint32_t scancode : _keys)
			events.push_back({ scancode, false });
		for (const uint32_t scancode : _modifiers)
			events.push_back({ scancode, false });
		if (_commands[0].isSent)
			events.push_back({ RDP_SCANCODE_LWIN, false });
		if (_commands[1].isSent)
			events.push_back({ RDP_SCANCODE_RWIN, false });
		_keys.clear();
		_modifiers.clear();
		_commands = {};
		return events;
	}

	std::vector<uint16_t> Wheel::scroll(double delta, bool isPrecise)
	{
		/* One step of a wheel is 120. Windows scrolls 3 lines with it, about 60 points. */
		constexpr double step = 120;
		_rest += delta * (isPrecise ? step / 60 : step);

		std::vector<uint16_t> events;
		int value = static_cast<int>(std::trunc(_rest));
		_rest -= value;
		value = std::clamp(value, -10 * 120, 10 * 120);
		while (value != 0)
		{
			const int part = std::clamp(value, -0xFF, 0xFF);
			value -= part;
			/* a two's complement of 9 bits, the sign has a name */
			events.push_back(
			    part > 0 ? static_cast<uint16_t>(part)
			             : static_cast<uint16_t>(PTR_FLAGS_WHEEL_NEGATIVE | (0x100 + part)));
		}
		return events;
	}
} // namespace mac
