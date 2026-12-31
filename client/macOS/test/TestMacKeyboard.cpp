/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * macOS client: test of keys and wheels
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

#include <freerdp/input.h>
#include <freerdp/scancode.h>
#include <winpr/input.h>

#include "../Backend/Keyboard.hpp"
#include "../../rail/test/check.hpp"

using namespace mac;

/* What NSEvent reports */
constexpr uint64_t leftShift = 0x20002;
constexpr uint64_t rightShift = 0x20004;
constexpr uint64_t leftCommand = 0x100008;
constexpr uint64_t rightOption = 0x80040;
constexpr uint64_t capsLock = 0x10000;

static KeyEvents down(uint32_t scancode)
{
	return { { scancode, true } };
}
static KeyEvents up(uint32_t scancode)
{
	return { { scancode, false } };
}

static void testKeys()
{
	Keyboard keyboard;
	CHECK(keyboard.key(APPLE_VK_ANSI_A, true, false, false) == down(RDP_SCANCODE_KEY_A));
	CHECK(keyboard.key(APPLE_VK_ANSI_A, true, true, false) ==
	      (KeyEvents{ { RDP_SCANCODE_KEY_A, true, true } }));
	CHECK(keyboard.key(APPLE_VK_ANSI_A, false, false, false) == up(RDP_SCANCODE_KEY_A));
	/* It was pressed in another window */
	CHECK(keyboard.key(APPLE_VK_ANSI_A, false, false, false).empty());

	/* would be Num Lock */
	CHECK(keyboard.key(APPLE_VK_ANSI_KeypadClear, true, false, false).empty());

	/* extended */
	CHECK(keyboard.key(APPLE_VK_LeftArrow, true, false, false) == down(RDP_SCANCODE_LEFT));
	CHECK(keyboard.key(APPLE_VK_Return, true, false, false) == down(RDP_SCANCODE_RETURN));

	/* the key left of 1 and the one left of Z */
	CHECK(keyboard.key(APPLE_VK_ANSI_Grave, true, false, false) == down(RDP_SCANCODE_OEM_3));
	CHECK(keyboard.key(APPLE_VK_ISO_Section, true, false, true) == down(RDP_SCANCODE_OEM_3));
	CHECK(keyboard.key(APPLE_VK_ANSI_Grave, true, false, true) == down(RDP_SCANCODE_OEM_102));
}

static void testModifiers()
{
	Keyboard keyboard;
	CHECK(keyboard.modifiers(leftShift) == down(RDP_SCANCODE_LSHIFT));
	CHECK(keyboard.modifiers(leftShift).empty());
	CHECK(keyboard.modifiers(leftShift | rightShift) == down(RDP_SCANCODE_RSHIFT));
	CHECK(keyboard.modifiers(rightShift) == up(RDP_SCANCODE_LSHIFT));
	CHECK(keyboard.modifiers(0) == up(RDP_SCANCODE_RSHIFT));
	/* AltGr */
	CHECK(keyboard.modifiers(rightOption) == down(RDP_SCANCODE_RMENU));
	CHECK(keyboard.modifiers(0) == up(RDP_SCANCODE_RMENU));
	/* an event made by a program does not tell the side */
	CHECK(keyboard.modifiers(0x20000) == down(RDP_SCANCODE_LSHIFT));
	CHECK(keyboard.modifiers(0) == up(RDP_SCANCODE_LSHIFT));

	const KeyEvents toggle = { { RDP_SCANCODE_CAPSLOCK, true }, { RDP_SCANCODE_CAPSLOCK, false } };
	CHECK(keyboard.modifiers(capsLock) == toggle);
	CHECK(keyboard.isCapsLockOn());
	CHECK(keyboard.modifiers(0) == toggle);
}

static void testCommand()
{
	Keyboard keyboard;
	/* alone: the start menu */
	CHECK(keyboard.modifiers(leftCommand).empty());
	CHECK(keyboard.modifiers(0) ==
	      (KeyEvents{ { RDP_SCANCODE_LWIN, true }, { RDP_SCANCODE_LWIN, false } }));

	/* with a key; macOS keeps the release of the key to itself */
	CHECK(keyboard.modifiers(leftCommand).empty());
	CHECK(keyboard.key(APPLE_VK_ANSI_R, true, false, false) ==
	      (KeyEvents{ { RDP_SCANCODE_LWIN, true }, { RDP_SCANCODE_KEY_R, true } }));
	CHECK(keyboard.modifiers(0) ==
	      (KeyEvents{ { RDP_SCANCODE_KEY_R, false }, { RDP_SCANCODE_LWIN, false } }));

	/* a shortcut of the menu: no Windows key at all */
	const KeyEvents copy = { { RDP_SCANCODE_LCONTROL, true },
		                     { RDP_SCANCODE_KEY_C, true },
		                     { RDP_SCANCODE_KEY_C, false },
		                     { RDP_SCANCODE_LCONTROL, false } };
	CHECK(keyboard.modifiers(leftCommand).empty());
	CHECK(keyboard.controlShortcut(APPLE_VK_ANSI_C) == copy);
	CHECK(keyboard.modifiers(0).empty());

	/* Command-Shift-Z is Control-Y */
	(void)keyboard.modifiers(leftCommand | leftShift);
	CHECK(keyboard.controlShortcut(APPLE_VK_ANSI_Y) ==
	      (KeyEvents{ { RDP_SCANCODE_LCONTROL, true },
	                  { RDP_SCANCODE_LSHIFT, false },
	                  { RDP_SCANCODE_KEY_Y, true },
	                  { RDP_SCANCODE_KEY_Y, false },
	                  { RDP_SCANCODE_LSHIFT, true },
	                  { RDP_SCANCODE_LCONTROL, false } }));
	CHECK(keyboard.modifiers(0) == up(RDP_SCANCODE_LSHIFT));
}

static void testRelease()
{
	Keyboard keyboard;
	(void)keyboard.modifiers(leftShift);
	(void)keyboard.key(APPLE_VK_ANSI_A, true, false, false);
	CHECK(keyboard.releaseAll() ==
	      (KeyEvents{ { RDP_SCANCODE_KEY_A, false }, { RDP_SCANCODE_LSHIFT, false } }));
	CHECK(keyboard.releaseAll().empty());

	/* A held back Windows key was never sent */
	(void)keyboard.modifiers(leftCommand);
	CHECK(keyboard.releaseAll().empty());
}

static void testWheel()
{
	Wheel wheel;
	CHECK(wheel.scroll(1, false) == std::vector<uint16_t>{ 120 });
	/* as in freerdp_client_send_wheel_event() */
	CHECK(wheel.scroll(-1, false) ==
	      std::vector<uint16_t>{ static_cast<uint16_t>(PTR_FLAGS_WHEEL_NEGATIVE | (0x100 - 120)) });
	CHECK(wheel.scroll(3, false) == (std::vector<uint16_t>{ 255, 105 }));

	/* small movements of a trackpad add up */
	int sum = 0;
	for (int i = 0; i < 100; i++)
	{
		for (const uint16_t value : wheel.scroll(0.3, true))
			sum += value;
	}
	CHECK((sum >= 59) && (sum <= 60));
}

int main()
{
	testKeys();
	testModifiers();
	testCommand();
	testRelease();
	testWheel();
	return 0;
}
