/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * Native macOS client: a picture from the server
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

/// Shows a picture from the server and sends keyboard and pointer to it.
class RemoteView: NSView {
	let session: RDPSession

	/// The surface may only be reused once another one is shown.
	private(set) var remoteFrame: RDPFrame?
	private var cursor = NSCursor.arrow

	init(session: RDPSession) {
		self.session = session
		super.init(frame: .zero)
		wantsLayer = true
		layerContentsRedrawPolicy = .never
	}

	@available(*, unavailable)
	required init?(coder: NSCoder) {
		fatalError("not used")
	}

	override func makeBackingLayer() -> CALayer {
		let layer = CALayer()
		layer.actions = ["contents": NSNull(), "bounds": NSNull(), "position": NSNull(), "backgroundColor": NSNull()]
		return layer
	}

	func show(_ frame: RDPFrame, scale: CGFloat) {
		layer?.contentsScale = scale
		layer?.contents = frame.surface
		remoteFrame = frame
	}

	func setCursor(_ cursor: NSCursor) {
		self.cursor = cursor
		if let window, window.isVisible, bounds.contains(convert(window.mouseLocationOutsideOfEventStream, from: nil)) {
			cursor.set()
		}
	}

	// MARK: - Pointer

	/// How the server finds the pointer depends on what the view shows.
	func movePointer(_ event: NSEvent) {
		session.movePointer(to: screenLocation(of: event))
	}

	func press(_ button: RDPMouseButton, down: Bool, _ event: NSEvent) {
		session.press(button, down: down, at: screenLocation(of: event))
	}

	/// Better than NSEvent.mouseLocation, which may be further already.
	private func screenLocation(of event: NSEvent) -> NSPoint {
		event.window?.convertPoint(toScreen: event.locationInWindow) ?? NSEvent.mouseLocation
	}

	override func updateTrackingAreas() {
		super.updateTrackingAreas()
		trackingAreas.forEach(removeTrackingArea)
		addTrackingArea(NSTrackingArea(rect: .zero, options: [.mouseMoved, .cursorUpdate, .activeInActiveApp, .inVisibleRect], owner: self))
	}

	override func cursorUpdate(with event: NSEvent) { cursor.set() }

	override func mouseMoved(with event: NSEvent) { movePointer(event) }
	override func mouseDragged(with event: NSEvent) { movePointer(event) }
	override func rightMouseDragged(with event: NSEvent) { movePointer(event) }
	override func otherMouseDragged(with event: NSEvent) { movePointer(event) }

	override func mouseDown(with event: NSEvent) { press(.left, down: true, event) }
	override func mouseUp(with event: NSEvent) { press(.left, down: false, event) }
	override func rightMouseDown(with event: NSEvent) { press(.right, down: true, event) }
	override func rightMouseUp(with event: NSEvent) { press(.right, down: false, event) }
	override func otherMouseDown(with event: NSEvent) { pressOther(event, down: true) }
	override func otherMouseUp(with event: NSEvent) { pressOther(event, down: false) }

	private func pressOther(_ event: NSEvent, down: Bool) {
		let buttons: [Int: RDPMouseButton] = [2: .middle, 3: .back, 4: .forward]
		if let button = buttons[event.buttonNumber] {
			press(button, down: down, event)
		}
	}

	override func scrollWheel(with event: NSEvent) {
		session.scroll(event)
	}

	// MARK: - Keyboard

	override var acceptsFirstResponder: Bool { true }

	override func keyDown(with event: NSEvent) {
		session.changeModifiers(event.modifierFlags)
		session.pressKey(event.keyCode, down: true, repeat: event.isARepeat)
	}

	override func keyUp(with event: NSEvent) {
		session.pressKey(event.keyCode, down: false, repeat: false)
	}

	override func flagsChanged(with event: NSEvent) {
		session.changeModifiers(event.modifierFlags)
	}

	/// Control and the key of the menu item
	@objc func sendRemoteShortcut(_ sender: NSMenuItem) {
		if let character = sender.keyEquivalent.first {
			sendControlShortcut(character)
		}
	}

	/// The server gets keys by their place, and that of a letter depends on the layout.
	func sendControlShortcut(_ character: Character) {
		if let keyCode = KeyboardLayout.keyCode(for: character) {
			session.sendControlShortcut(keyCode)
		}
	}

	@objc func sendSecureAttention(_ sender: Any?) {
		let keys: [UInt16] = [0x3B, 0x3A, 0x75] // Control, Option, Forward Delete
		keys.forEach { session.pressKey($0, down: true, repeat: false) }
		keys.reversed().forEach { session.pressKey($0, down: false, repeat: false) }
	}
}
