/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * Native macOS client: the icon of a RemoteApp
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

import AppKit

/// The server only sends icons of 32 pixels, too few for the Dock. Tools that make .rdp files, such as
/// RemoteApp Tool, put the whole icon of the program into an .ico file of the same name.
enum ProgramIcon {
	static func beside(_ file: URL) -> NSImage? {
		let url = file.deletingPathExtension().appendingPathExtension("ico")
		guard let icon = NSImage(contentsOf: url), icon.isValid, !icon.representations.isEmpty else { return nil }
		/* That of the Dock. AppKit takes the best of the pictures for it. */
		icon.size = NSSize(width: 128, height: 128)
		return icon
	}
}
