/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * Native macOS client: the clipboard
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

/// Tells a session about the clipboard of macOS and puts there what comes from the server.
@MainActor
final class ClipboardController {
	private let session: RDPSession
	private let pasteboard = NSPasteboard.general
	private var changeCount: Int
	private var timer: Timer?

	init(session: RDPSession) {
		self.session = session
		changeCount = pasteboard.changeCount
		announce()
		/* macOS has no notification for this. */
		timer = Timer.scheduledTimer(withTimeInterval: 0.5, repeats: true) { [weak self] _ in
			MainActor.assumeIsolated { self?.check() }
		}
	}

	func stop() {
		timer?.invalidate()
		timer = nil
	}

	private func check() {
		if pasteboard.changeCount != changeCount {
			changeCount = pasteboard.changeCount
			announce()
		}
	}

	/// Only says what is there. The content is not read until somebody pastes it on the server.
	private func announce() {
		session.clipboardChanged(withText: pasteboard.availableType(from: [.string]) != nil,
		                         image: pasteboard.availableType(from: [.tiff, .png]) != nil)
	}

	var text: String? { pasteboard.string(forType: .string) }

	var bitmap: Data? {
		guard let data = pasteboard.data(forType: .tiff) ?? pasteboard.data(forType: .png) else { return nil }
		return NSBitmapImageRep(data: data)?.representation(using: .bmp, properties: [:])
	}

	func set(text: String) {
		pasteboard.clearContents()
		pasteboard.setString(text, forType: .string)
		changeCount = pasteboard.changeCount
	}

	func set(image: NSImage) {
		pasteboard.clearContents()
		pasteboard.writeObjects([image])
		changeCount = pasteboard.changeCount
	}
}
