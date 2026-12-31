/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * Native macOS client: the application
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

/// Starts connections: from the command line, from a file or from the form.
@MainActor
final class AppDelegate: NSObject, NSApplicationDelegate {
	private let store = ConnectionStore()
	private var sessions: [SessionController] = []
	private var formWindow: NSWindow?
	private var hasOpenedFile = false
	private var openReports = 0

	func applicationDidFinishLaunching(_ notification: Notification) {
		NSApp.mainMenu = MainMenu.make()
		NSApp.activate()

		/* Finder and Xcode add arguments of their own. */
		let arguments = CommandLine.arguments.dropFirst().filter { !$0.hasPrefix("-psn_") && !$0.hasPrefix("-NS") && !$0.hasPrefix("-Apple") && $0 != "YES" && $0 != "NO" }
		if !arguments.isEmpty {
			connectFromCommandLine(Array(arguments))
		} else if !hasOpenedFile {
			showForm(store.recent.first ?? ConnectionSettings())
		}
	}

	private func connectFromCommandLine(_ arguments: [String]) {
		let request = RDPConnectionRequest()
		request.arguments = ["FreeRDP"] + arguments
		let session = SessionController { [weak self] session, error in
			self?.finish(session, error) {
				exit(error == nil ? EXIT_SUCCESS : EXIT_FAILURE)
			}
		}
		if let file = arguments.first, file.lowercased().hasSuffix(".rdp"), !arguments.contains(where: { $0.hasPrefix("/app") }) {
			session.programIcon = ProgramIcon.beside(URL(fileURLWithPath: file))
		}
		switch session.configure(request) {
		case .ready:
			sessions.append(session)
			session.start()
		case .printed:
			exit(EXIT_SUCCESS)
		default:
			exit(EXIT_FAILURE)
		}
	}

	private func connect(_ settings: ConnectionSettings, password: String) {
		let session = SessionController { [weak self] session, error in
			self?.finish(session, error) {
				self?.showForm(settings)
			}
		}
		guard session.configure(settings.request(password: password)) == .ready else {
			Self.report("These settings are not valid. The console shows which argument is wrong.")
			return
		}
		if let file = settings.file, settings.mode == .desktop || settings.program.trimmed.isEmpty {
			session.programIcon = ProgramIcon.beside(file)
		}
		store.add(settings)
		sessions.append(session)
		formWindow?.close()
		session.start()
	}

	/// - Parameter last: what to do if there is no other session
	private func finish(_ session: SessionController, _ error: String?, last: @escaping @MainActor () -> Void) {
		sessions.removeAll { $0 === session }
		guard let error else {
			if sessions.isEmpty { last() }
			return
		}
		/* This is called from the main queue, which would stand still while the alert waits, and the
		 * other sessions with it. The run loop has no such problem. */
		openReports += 1
		RunLoop.main.perform(inModes: [.common]) { [weak self] in
			MainActor.assumeIsolated {
				Self.report(error)
				guard let self else { return }
				self.openReports -= 1
				if self.sessions.isEmpty { last() }
			}
		}
	}

	private static func report(_ error: String) {
		let alert = NSAlert()
		alert.alertStyle = .warning
		alert.messageText = "The connection ended"
		alert.informativeText = error
		NSApp.activate()
		alert.runModal()
	}

	// MARK: - The form

	@objc func newConnection(_ sender: Any?) {
		showForm(store.recent.first ?? ConnectionSettings())
	}

	private func showForm(_ settings: ConnectionSettings) {
		formWindow?.close()
		let form = ConnectionForm(settings: settings, store: store) { [weak self] in self?.connect($0, password: $1) }
		let window = NSWindow(contentViewController: NSHostingController(rootView: form))
		window.title = "New Connection"
		window.styleMask = [.titled, .closable, .miniaturizable]
		window.isReleasedWhenClosed = false
		window.center()
		window.makeKeyAndOrderFront(nil)
		formWindow = window
	}

	@objc func openDocument(_ sender: Any?) {
		let panel = NSOpenPanel()
		panel.allowedContentTypes = [.rdpFile]
		if panel.runModal() == .OK, let url = panel.url {
			open(url)
		}
	}

	func application(_ application: NSApplication, open urls: [URL]) {
		hasOpenedFile = true
		urls.forEach(open)
	}

	private func open(_ file: URL) {
		var settings = ConnectionSettings()
		settings.file = file
		showForm(settings)
	}

	// MARK: - The application

	/// The windows of a RemoteApp come and go, so only the form counts.
	func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool {
		sessions.isEmpty && openReports == 0
	}

	func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows: Bool) -> Bool {
		if !hasVisibleWindows && sessions.isEmpty {
			newConnection(nil)
		}
		return true
	}

	func applicationWillTerminate(_ notification: Notification) {
		sessions.forEach { $0.stop() }
	}

	func applicationSupportsSecureRestorableState(_ app: NSApplication) -> Bool { true }
}
