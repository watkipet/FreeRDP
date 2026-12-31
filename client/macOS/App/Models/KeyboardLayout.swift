/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * Native macOS client: the keys of the current keyboard layout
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

import Carbon.HIToolbox

/// Finds keys by what is printed on them.
@MainActor
enum KeyboardLayout {
	/// Where the letters of the shortcuts are on a US keyboard. A layout without Latin letters, such as
	/// a Russian one, uses the same places for shortcuts.
	private static let us: [Character: UInt16] = [
		"a": 0x00, "s": 0x01, "f": 0x03, "z": 0x06, "x": 0x07, "c": 0x08, "v": 0x09, "y": 0x10, "p": 0x23
	]

	/// - Returns: the key code of macOS
	static func keyCode(for character: Character) -> UInt16? {
		guard let source = TISCopyCurrentKeyboardLayoutInputSource()?.takeRetainedValue(),
		      let property = TISGetInputSourceProperty(source, kTISPropertyUnicodeKeyLayoutData),
		      let data = Unmanaged<CFData>.fromOpaque(property).takeUnretainedValue() as Data? else { return us[character] }
		return keyCode(for: character, layout: data) ?? us[character]
	}

	/// - Parameter layout: in the format of a uchr resource
	static func keyCode(for character: Character, layout: Data) -> UInt16? {
		layout.withUnsafeBytes { bytes in
			guard let layout = bytes.bindMemory(to: UCKeyboardLayout.self).baseAddress else { return nil }
			/* The keys with letters are among the first 50. */
			return (UInt16(0)..<50).first { code in
				var deadKeys: UInt32 = 0
				var length = 0
				var characters = [UniChar](repeating: 0, count: 4)
				let status = UCKeyTranslate(layout, code, UInt16(kUCKeyActionDisplay), 0, UInt32(LMGetKbdType()), OptionBits(kUCKeyTranslateNoDeadKeysMask),
				                            &deadKeys, characters.count, &length, &characters)
				return status == noErr && String(utf16CodeUnits: characters, count: length) == String(character)
			}
		}
	}
}
