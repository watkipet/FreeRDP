/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * Native macOS client: the content of a RemoteApp window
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

/// The content of one remote window, pixel by pixel.
final class RemoteWindowView: RemoteView {
	override init(session: RDPSession) {
		super.init(session: session)
		/* The user may resize the window before the server has drawn the new size. */
		layer?.contentsGravity = .topLeft
	}

	/// A click into a window in the background does what it does on Windows.
	override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }

	/// What the server has not drawn yet
	var fillsEmptyArea = false {
		didSet { layer?.backgroundColor = fillsEmptyArea ? NSColor.windowBackgroundColor.cgColor : nil }
	}
}
