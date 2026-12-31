/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * Native macOS client: a connection and its windows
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
import SwiftUI

/// Runs one connection: creates its windows and passes messages between them and the server.
@MainActor
final class SessionController: NSObject, RDPSessionDelegate {
	private let session = RDPSession()
	private let ended: (SessionController, _ error: String?) -> Void

	private var model: SessionModel?
	private var progressWindow: NSWindow?
	private var desktop: DesktopWindowController?
	private var windows: [UInt64: RemoteWindowController] = [:]
	private var clipboard: ClipboardController?
	private var cursor = NSCursor.arrow
	private var scale: CGFloat = 1
	/// According to the server
	private var activeWindow: UInt64?
	private var isActive = false

	/// Better than those of the server
	var programIcon: NSImage?

	/// - Parameter ended: the connection is over; without an error on purpose
	init(ended: @escaping (SessionController, _ error: String?) -> Void) {
		self.ended = ended
		super.init()
		session.delegate = self

		let center = NotificationCenter.default
		center.addObserver(self, selector: #selector(screensChanged), name: NSApplication.didChangeScreenParametersNotification, object: nil)
		center.addObserver(self, selector: #selector(focusChanged), name: NSWindow.didBecomeKeyNotification, object: nil)
		center.addObserver(self, selector: #selector(focusChanged), name: NSWindow.didResignKeyNotification, object: nil)
	}

	func configure(_ request: RDPConnectionRequest) -> RDPConfiguration {
		session.configure(request)
	}

	func start() {
		session.setScreens(NSScreen.screens)
		model = SessionModel(title: session.host)
		showProgress()
		session.start()
	}

	func stop() {
		session.stop()
	}

	// MARK: - Progress and questions

	private func showProgress() {
		guard progressWindow == nil, let model else { return }
		let view = SessionProgress(model: model) { [weak self] in self?.stop() }
		let controller = NSHostingController(rootView: view)
		controller.sizingOptions = .preferredContentSize
		let window = NSWindow(contentViewController: controller)
		window.styleMask = [.titled]
		window.title = model.title
		window.isReleasedWhenClosed = false
		window.center()
		window.makeKeyAndOrderFront(nil)
		progressWindow = window
	}

	private func hideProgress() {
		progressWindow?.close()
		progressWindow = nil
	}

	private func ask(_ question: SessionModel.Question) {
		model?.question = question
		showProgress()
		NSApp.activate()
		progressWindow?.makeKeyAndOrderFront(nil)
	}

	func session(_ session: RDPSession, needsCredentials question: RDPCredentialQuestion) { ask(.credentials(question)) }
	func session(_ session: RDPSession, needsTrust question: RDPCertificateQuestion) { ask(.trust(question)) }
	func session(_ session: RDPSession, showsMessage question: RDPMessageQuestion) { ask(.message(question)) }

	func sessionCancelledQuestions(_ session: RDPSession) {
		model?.question = nil
		model?.status = "Disconnecting…"
	}

	// MARK: - Connection

	func sessionDidConnect(_ session: RDPSession) {
		/* The progress window stays until there is something to see. */
		model?.status = session.isRemoteApp ? "Starting the program…" : "Preparing the desktop…"
		if clipboard == nil {
			clipboard = ClipboardController(session: session)
		}
	}

	func sessionWillReconnect(_ session: RDPSession) {
		model?.status = "The connection was lost. Reconnecting…"
		hasShownWindow = false
		showProgress()
	}

	func session(_ session: RDPSession, didEndWithError error: String?) {
		NotificationCenter.default.removeObserver(self)
		hideProgress()
		clipboard?.stop()
		desktop?.remove()
		windows.values.forEach { $0.remove() }
		windows = [:]
		icons = [:]
		if Self.dockOwner === self {
			Self.dockOwner = nil
			NSApp.applicationIconImage = nil
		}
		ended(self, error)
	}

	// MARK: - Desktop

	func session(_ session: RDPSession, setDesktopVisible visible: Bool) {
		if visible && desktop == nil {
			desktop = DesktopWindowController(session: session, title: session.host) { [weak self] in self?.stop() }
			desktop?.setCursor(cursor)
		}
		desktopIsWanted = visible
		if !visible {
			desktop?.setVisible(false)
			/* The program starts after a question of the sign-in screen. Later the desktop only covers it,
			 * and it may have no window at all. */
			if !hasShownWindow {
				showProgress()
			}
		}
	}

	private var hasShownWindow = false
	/// The window waits for its first picture.
	private var desktopIsWanted = false
	private var desktopSize = NSSize(width: 1024, height: 768)

	func session(_ session: RDPSession, didResizeDesktop size: NSSize, scale: CGFloat) {
		self.scale = scale
		desktopSize = size
	}

	func session(_ session: RDPSession, didDrawDesktop frame: RDPFrame) {
		guard desktopIsWanted, let desktop else { return }
		desktop.desktopResized(to: desktopSize)
		desktop.show(frame, scale: scale)
		hideProgress()
		desktop.setVisible(true)
	}

	// MARK: - RemoteApp

	func session(_ session: RDPSession, didChangeWindow info: RDPWindowInfo) {
		if let window = windows[info.windowID] {
			/* AppKit decides about the kind of a window once and for all. */
			if window.isPopup == info.isPopup {
				window.apply(info)
				updateDockIcon()
				return
			}
			window.remove()
		}
		windows[info.windowID] = RemoteWindowController(session: session, info: info, cursor: cursor)
	}

	func session(_ session: RDPSession, didCloseWindow windowID: UInt64) {
		windows.removeValue(forKey: windowID)?.remove()
		icons[windowID] = nil
	}

	func session(_ session: RDPSession, didDraw frame: RDPFrame, inWindow windowID: UInt64) {
		guard let window = windows[windowID] else { return }
		let wasOnScreen = window.isOnScreen
		window.show(frame, scale: scale)
		if window.isOnScreen && !wasOnScreen {
			/* The server may have activated it before there was anything to show. */
			if progressWindow != nil || windowID == activeWindow {
				window.activate()
			}
			/* After that, or AppKit would choose a key window itself. */
			hideProgress()
			hasShownWindow = true
			updateDockIcon()
		}
	}

	func session(_ session: RDPSession, didSetIcon icon: NSImage, ofWindow windowID: UInt64) {
		icons[windowID] = icon
		updateDockIcon()
	}

	/// The program stands for itself in the Dock. Others may run beside it that nobody sees, such as those
	/// Windows starts for every user: their windows are hidden or far off the screens.
	private func updateDockIcon() {
		let isOwner = Self.dockOwner === self
		guard isOwner || isActive || Self.dockOwner == nil,
		      let activeWindow, let icon = programIcon ?? icons[activeWindow], !isOwner || icon !== dockIcon,
		      let window = windows[activeWindow], window.isOnScreen, !window.isPopup, let frame = window.window?.frame,
		      NSScreen.screens.contains(where: { $0.frame.intersects(frame) })
		else { return }
		Self.dockOwner = self
		dockIcon = icon
		NSApp.applicationIconImage = icon
	}

	private var icons: [UInt64: NSImage] = [:]
	private var dockIcon: NSImage?
	/// All sessions share the Dock: it shows the program that the user worked with last.
	private static weak var dockOwner: SessionController?

	func session(_ session: RDPSession, didBegin move: RDPLocalMove) {
		windows[move.windowID]?.begin(move)
	}

	func session(_ session: RDPSession, didCancelMoveOfWindow windowID: UInt64) {
		windows[windowID]?.cancelMove()
	}

	func session(_ session: RDPSession, didActivateWindow windowID: UInt64) {
		activeWindow = windowID
		windows[windowID]?.activate()
		updateDockIcon()
	}

	func session(_ session: RDPSession, didOrderWindows windowIDs: [NSNumber]) {
		let wanted = windowIDs.compactMap { windows[$0.uint64Value] }.filter { $0.isOnScreen && !$0.isPopup }.compactMap(\.window)
		var current: [NSWindow] = []
		/* NSApp.orderedWindows leaves out panels. */
		NSApp.enumerateWindows(options: .orderedFrontToBack) { window, _ in
			if wanted.contains(window) {
				current.append(window)
			}
		}
		guard current != wanted else { return }
		for (upper, lower) in zip(wanted, wanted.dropFirst()) {
			lower.order(.below, relativeTo: upper.windowNumber)
		}
	}

	// MARK: - Everything else

	func session(_ session: RDPSession, didChange cursor: NSCursor) {
		self.cursor = cursor
		desktop?.setCursor(cursor)
		windows.values.forEach { $0.setCursor(cursor) }
	}

	func session(_ session: RDPSession, didCopyText text: String) { clipboard?.set(text: text) }
	func session(_ session: RDPSession, didCopy image: NSImage) { clipboard?.set(image: image) }
	func text(for session: RDPSession) -> String? { clipboard?.text }
	func bitmap(for session: RDPSession) -> Data? { clipboard?.bitmap }

	@objc private func screensChanged(_ notification: Notification) {
		session.setScreens(NSScreen.screens)
	}

	/// The focus only leaves the server when it leaves all windows of the session. Between two of them
	/// the server must not hear about it, or menus would close.
	@objc private func focusChanged(_ notification: Notification) {
		DispatchQueue.main.async { [self] in
			let key = NSApp.keyWindow
			let remote = windows.values.first { $0.window === key }
			let isActive = key != nil && (remote != nil || desktop?.window === key)
			guard isActive != self.isActive else { return }
			self.isActive = isActive
			if isActive {
				session.focusGained(NSEvent.modifierFlags)
				updateDockIcon()
			} else {
				session.focusLost()
				if let lastKey {
					session.activateWindow(lastKey, active: false)
				}
			}
		}
		if notification.name == NSWindow.didBecomeKeyNotification,
		   let entry = windows.first(where: { $0.value.window === notification.object as AnyObject }) {
			lastKey = entry.key
		}
	}

	private var lastKey: UInt64?
}
