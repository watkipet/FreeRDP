/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * Native macOS client: the window with the remote desktop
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

/// The window with the whole remote desktop.
@MainActor
final class DesktopWindowController: NSWindowController, NSWindowDelegate {
	private let session: RDPSession
	private let desktopView: DesktopView
	private let userClosed: () -> Void
	private var hasSize = false

	init(session: RDPSession, title: String, userClosed: @escaping () -> Void) {
		self.session = session
		self.userClosed = userClosed
		desktopView = DesktopView(session: session)
		let window = NSWindow(contentRect: .zero, styleMask: [.titled, .closable, .miniaturizable, .resizable], backing: .buffered, defer: false)
		super.init(window: window)

		window.title = title
		window.isReleasedWhenClosed = false
		window.contentView = desktopView
		window.initialFirstResponder = desktopView
		window.contentMinSize = NSSize(width: 200, height: 200)
		window.collectionBehavior = [.fullScreenPrimary]
		window.tabbingMode = .disallowed
		window.delegate = self
	}

	@available(*, unavailable)
	required init?(coder: NSCoder) {
		fatalError("not used")
	}

	func setVisible(_ visible: Bool) {
		guard let window, visible != window.isVisible else { return }
		if visible {
			window.makeKeyAndOrderFront(nil)
			/* For a RemoteApp it only shows a question for a moment. */
			if session.isFullScreen && !session.isRemoteApp && !window.styleMask.contains(.fullScreen) {
				window.toggleFullScreen(nil)
			}
		} else {
			window.orderOut(nil)
		}
	}

	func desktopResized(to size: NSSize) {
		/* Later changes are an answer to the size of the window. */
		guard let window, !hasSize else { return }
		hasSize = true
		window.setContentSize(size)
		if let screen = window.screen ?? NSScreen.main {
			window.setFrame(window.frame.intersection(NSRect(origin: window.frame.origin, size: screen.visibleFrame.size)), display: false)
		}
		window.center()
	}

	func show(_ frame: RDPFrame, scale: CGFloat) {
		let isFirst = desktopView.remoteFrame == nil
		desktopView.show(frame, scale: scale)
		if isFirst {
			/* The window may be smaller than the desktop or already in full screen. */
			session.resizeDesktop(desktopView.bounds.size)
		}
	}

	func setCursor(_ cursor: NSCursor) {
		desktopView.setCursor(cursor)
	}

	func windowWillClose(_ notification: Notification) {
		userClosed()
	}

	func remove() {
		window?.delegate = nil
		window?.close()
	}
}
