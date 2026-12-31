/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * Native macOS client: the view of the remote desktop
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

/// The whole remote desktop, scaled to fit.
final class DesktopView: RemoteView {
	override init(session: RDPSession) {
		super.init(session: session)
		layer?.contentsGravity = .resizeAspect
		layer?.backgroundColor = .black
		layer?.isOpaque = true
	}

	private func location(of event: NSEvent) -> NSPoint {
		let point = convert(event.locationInWindow, from: nil)
		return NSPoint(x: point.x, y: bounds.height - point.y)
	}

	override func movePointer(_ event: NSEvent) {
		session.movePointer(to: location(of: event), inDesktopView: bounds.size)
	}

	override func press(_ button: RDPMouseButton, down: Bool, _ event: NSEvent) {
		session.press(button, down: down, at: location(of: event), inDesktopView: bounds.size)
	}

	override func setFrameSize(_ newSize: NSSize) {
		super.setFrameSize(newSize)
		if remoteFrame != nil {
			session.resizeDesktop(newSize)
		}
	}
}
