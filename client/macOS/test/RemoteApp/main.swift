/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * Native macOS client: a test of the user interface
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

/* Uses a RemoteApp of RailTestServer the way a user would. The events go to this application only:
 * the pointer does not move, and other applications do not notice. */

@MainActor
final class RemoteAppTest {
	private let server = Process()
	private let log = ServerLog()
	private let mode: String
	private var session: SessionController?
	private var end: (error: String?, Void)?
	private var failures = 0
	private var pointer = NSPoint.zero
	private var isPressed = false
	private let scale = NSScreen.screens[0].backingScaleFactor
	private var port = 0

	init(mode: String) {
		self.mode = mode
		Pointer.location = { [unowned self] in self.pointer }
		NotificationCenter.default.addObserver(forName: NSApplication.didResignActiveNotification, object: nil, queue: .main) { _ in
			print("     the application lost the focus, so what fails below may be no error: try again and leave the computer alone")
		}
		Pointer.isPressed = { [unowned self] in self.isPressed }
	}

	// MARK: - Tools

	private func check(_ isRight: Bool, _ what: String) {
		print("\(isRight ? "ok  " : "FAIL") \(what)")
		if !isRight {
			failures += 1
			print("     active: \(NSApp.isActive), key window: \(NSApp.keyWindow?.title ?? "none")")
		}
	}

	@discardableResult
	private func wait(_ what: String, seconds: Double = 5, until condition: () -> Bool) async -> Bool {
		let limit = Date(timeIntervalSinceNow: seconds)
		while !condition() && Date() < limit {
			try? await Task.sleep(for: .milliseconds(20))
		}
		let isRight = condition()
		check(isRight, what)
		return isRight
	}

	private func settle() async { try? await Task.sleep(for: .milliseconds(300)) }

	private var windows: [RemoteWindow] { NSApp.windows.compactMap { $0 as? RemoteWindow }.filter { $0.isVisible && $0.title != "Far away" } }
	private func window(_ title: String) -> RemoteWindow? {
		NSApp.windows.compactMap { $0 as? RemoteWindow }.first { $0.title == title && ($0.isVisible || $0.isMiniaturized) }
	}

	private var order: [NSWindow] {
		var windows: [NSWindow] = []
		NSApp.enumerateWindows(options: .orderedFrontToBack) { window, _ in windows.append(window) }
		return windows
	}

	/// From pixels of the server to points on the screen
	private func point(_ x: CGFloat, _ y: CGFloat) -> NSPoint {
		NSPoint(x: x / scale, y: NSScreen.screens[0].frame.maxY - y / scale)
	}

	private func isAt(_ window: NSWindow?, _ left: CGFloat, _ top: CGFloat, _ width: CGFloat, _ height: CGFloat) -> Bool {
		let origin = point(left, top + height)
		return window?.frame == NSRect(x: origin.x, y: origin.y, width: width / scale, height: height / scale)
	}

	/// As 0xAARRGGBB
	private func pixel(_ window: NSWindow?, _ x: Int, _ y: Int) -> UInt32 {
		let content = window?.contentView
		/* That of a menu is in front of its background. */
		let view = content as? RemoteView ?? content?.subviews.lazy.compactMap { $0 as? RemoteView }.first
		guard let frame = view?.remoteFrame else { return 0 }
		let surface = frame.surface
		guard x < surface.width, y < surface.height else { return 1 }
		surface.lock(options: .readOnly, seed: nil)
		defer { surface.unlock(options: .readOnly, seed: nil) }
		return surface.baseAddress.loadUnaligned(fromByteOffset: y * surface.bytesPerRow + x * 4, as: UInt32.self)
	}

	private func mouse(_ type: NSEvent.EventType, in window: NSWindow, _ x: CGFloat, _ y: CGFloat) {
		pointer = point(x, y)
		if type == .leftMouseDown { isPressed = true }
		if type == .leftMouseUp { isPressed = false }
		let event = NSEvent.mouseEvent(with: type, location: window.convertPoint(fromScreen: pointer), modifierFlags: [], timestamp: ProcessInfo.processInfo.systemUptime,
		                               windowNumber: window.windowNumber, context: nil, eventNumber: 0, clickCount: 1, pressure: 1)
		NSApp.postEvent(event!, atStart: false)
	}

	private func click(_ window: NSWindow, _ x: CGFloat, _ y: CGFloat) async {
		mouse(.leftMouseDown, in: window, x, y)
		try? await Task.sleep(for: .milliseconds(50))
		mouse(.leftMouseUp, in: window, x, y)
	}

	private func drag(_ window: NSWindow, from: (CGFloat, CGFloat), to: (CGFloat, CGFloat)) async {
		mouse(.leftMouseDown, in: window, from.0, from.1)
		await settle()
		for step in 1...10 {
			let part = CGFloat(step) / 10
			mouse(.leftMouseDragged, in: window, from.0 + (to.0 - from.0) * part, from.1 + (to.1 - from.1) * part)
			try? await Task.sleep(for: .milliseconds(15))
		}
		mouse(.leftMouseUp, in: window, to.0, to.1)
	}

	// MARK: - Connection

	private func startServer(_ arguments: [String]) async -> Bool {
		port = Int.random(in: 20000...40000)
		server.executableURL = URL(fileURLWithPath: arguments[0])
		server.arguments = [String(port), arguments[1], arguments[2]] + (mode == "gfx" ? ["gfx"] : [])
		let pipe = Pipe()
		server.standardOutput = pipe
		pipe.fileHandleForReading.readabilityHandler = { [log] in log.add($0.availableData) }
		do { try server.run() } catch { print("cannot start the server: \(error)"); return false }
		return await wait("the server runs") { log.contains("listening") }
	}

	private func connect(_ program: String?, user: String = "test") {
		end = nil
		let session = SessionController { [unowned self] _, error in self.end = (error, ()) }
		let request = RDPConnectionRequest()
		request.arguments = ["FreeRDP", "/v:127.0.0.1:\(port)", "/cert:ignore", "/u:\(user)", "/p:test", "/log-level:ERROR"] + (mode == "gfx" ? [] : ["-gfx"])
			+ (program.map { ["/app:program:\($0)"] } ?? ["/size:800x600"])
		check(session.configure(request) == .ready, "the arguments are valid")
		self.session = session
		session.start()
	}

	func run(_ arguments: [String]) async -> Int32 {
		guard await startServer(arguments) else { return EXIT_FAILURE }
		await useProgram()
		await startMissingProgram()
		if mode == "legacy" {
			await answerQuestion()
			await useDesktop()
		}
		server.terminate()
		if failures > 0 { print("--- server\n\(log.text)") }
		print("\(failures) failed")
		return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE
	}

	// MARK: - Steps

	private func useProgram() async {
		connect("||test")
		guard await wait("two windows appear", seconds: 10, until: { windows.count == 2 }),
		      let one = window("Test – One"), let two = window("Test – Two") else { return }
		await settle()
		check(isAt(one, 120, 120, 600, 400), "window one is where the server put it")
		check(isAt(two, 420, 320, 500, 350), "window two is where the server put it")
		check(pixel(two, 5, 345) == 0xFF00FF00 && pixel(two, 495, 345) == 0xFF0000FF, "the picture is the right way up")
		check(NSApp.isActive, "the application is active (the rest needs it)")
		check(two.isKeyWindow, "the window that the server made active is the key window")

		check(log.text.components(separatedBy: "start ||test").count == 2, "the program starts only once")

		await wait("the Dock shows the icon of the active window") { dockColor == "blue" }

		await clickMenu(in: two)
		await typeKeys(in: two)
		await useShortcut(in: two)
		await scroll(in: two)
		await moveAndResize(one, behind: two)
		await minimize(one)
		await moveLocally(one)
		await close(one, two)
	}

	/// It is behind the menu, without the border of 5 pixels, and stays at the top like the picture.
	private func checkBlur(of menu: RemoteWindow) {
		guard let content = menu.contentView, let blur = content.subviews.lazy.compactMap({ $0 as? NSVisualEffectView }).first else {
			check(false, "the menu has a blurred background")
			return
		}
		let border = 5 / scale
		check(!blur.isHidden && blur.frame == content.bounds.insetBy(dx: border, dy: border), "the blur is behind the menu only")
		let size = content.frame.size
		content.setFrameSize(NSSize(width: size.width, height: size.height + 40))
		check(content.bounds.maxY - blur.frame.maxY == border, "the blur stays at the top when the menu grows")
		content.setFrameSize(size)
	}

	private func clickMenu(in window: RemoteWindow) async {
		await click(window, 600, 500)
		await wait("the server gets the click at the right place") { log.contains("button 0x9000 at 600,500") && log.contains("button 0x1000 at 600,500") }
		await wait("a menu opens") { windows.contains(where: \.isPopup) }
		await settle()
		guard let menu = windows.first(where: \.isPopup) else { return }
		check(isAt(menu, 600, 500, 160, 110), "the menu is at the pointer")
		check(window.isKeyWindow && NSApp.keyWindow === window, "the menu does not take the focus")
		check(menu.level > window.level, "the menu is above the windows")
		check(pixel(menu, 80, 55) == (mode == "gfx" ? 0xC0B0B0B0 : 0xFFB0B0B0), "the menu has its picture")
		if mode == "gfx" { checkBlur(of: menu) }
		if mode == "gfx" { check(pixel(menu, 1, 1) >> 24 == 0x40, "the border of the menu is translucent") }
		await click(menu, 650, 550)
		await wait("the next click closes the menu") { !windows.contains(where: \.isPopup) }
	}

	private func typeKeys(in window: RemoteWindow) async {
		await settle()
		let before = pixel(window, 100, 100)
		for type in [NSEvent.EventType.keyDown, .keyUp] {
			let event = NSEvent.keyEvent(with: type, location: .zero, modifierFlags: [], timestamp: ProcessInfo.processInfo.systemUptime, windowNumber: window.windowNumber,
			                             context: nil, characters: "a", charactersIgnoringModifiers: "a", isARepeat: false, keyCode: 0)
			NSApp.postEvent(event!, atStart: false)
		}
		await wait("the server gets the key") { log.contains("key down 0x1e") && log.contains("key up 0x1e") }
		await wait("the window is drawn again") { pixel(window, 100, 100) != before }
	}

	/// Command-Shift-Z is Redo, Control-Y on Windows. The keys depend on the layout of this Mac.
	private func useShortcut(in window: RemoteWindow) async {
		guard let y = KeyboardLayout.keyCode(for: "y"), let z = KeyboardLayout.keyCode(for: "z") else { return }
		let before = log.text.count
		/* AppKit compares the shortcuts of the menu with what only such an event contains. */
		func post(_ keyCode: UInt16, down: Bool, _ flags: CGEventFlags) {
			guard let key = CGEvent(keyboardEventSource: nil, virtualKey: keyCode, keyDown: down) else { return }
			key.flags = flags
			if let event = NSEvent(cgEvent: key) {
				NSApp.postEvent(event, atStart: false)
			}
		}
		let shift: CGEventFlags = [.maskCommand, .maskShift]
		post(0x38, down: true, shift)
		post(z, down: true, shift)
		post(0x38, down: false, [])
		await wait("the shortcut arrives and nothing stays pressed") { log.text.dropFirst(before).contains("key up 0x2a") }
		await settle()
		let keys = log.text.dropFirst(before).split(separator: "\n").filter { $0.hasPrefix("key ") }.map(String.init)
		let wanted = ["down 0x1d", "up 0x2a", y == 0x10 ? "down 0x15" : "down", y == 0x10 ? "up 0x15" : "up", "down 0x2a", "up 0x1d", "up 0x2a"]
		let rest = keys.dropFirst()
		check(keys.first == "key down 0x2a" && rest.count == wanted.count && zip(rest, wanted).allSatisfy { $0.hasPrefix("key " + $1) }, "Redo is Control-Y: \(keys.joined(separator: ", "))")
	}

	private func scroll(in window: RemoteWindow) async {
		guard let event = CGEvent(scrollWheelEvent2Source: nil, units: .line, wheelCount: 1, wheel1: 1, wheel2: 0, wheel3: 0), let scroll = NSEvent(cgEvent: event) else { return }
		window.contentView?.scrollWheel(with: scroll)
		await wait("the server gets the wheel") { log.contains("wheel 0x02") }
	}

	private func moveAndResize(_ one: RemoteWindow, behind two: RemoteWindow) async {
		await drag(one, from: (300, 130), to: (500, 230))
		await wait("the server learns where the window went") { log.contains("window 1 at 320,220 600x400") }
		await settle()
		check(isAt(one, 320, 220, 600, 400), "the window moved with the pointer")
		check(one.isKeyWindow, "the click activated the window")
		await wait("the icon in the Dock is that of this window now") { dockColor == "green" }
		check(order.firstIndex(of: one)! < order.firstIndex(of: two)!, "the active window is in front")

		await drag(one, from: (917, 617), to: (1017, 717))
		await wait("the server learns the new size") { log.contains("window 1 at 320,220 700x500") }
		await wait("the picture has the new size") { (one.contentView as? RemoteView)?.remoteFrame?.surface.width == 700 && pixel(one, 5, 495) == 0xFF00FF00 }
		check(isAt(one, 320, 220, 700, 500), "the window has the new size")
	}

	private func minimize(_ window: RemoteWindow) async {
		await click(window, 320 + 700 - 45, 230)
		await wait("the minimize button of the program minimizes the window") { window.isMiniaturized }
		await settle()
		window.deminiaturize(nil)
		await wait("the Dock restores it on the server") { log.contains("command 0xf120 for 1") }
		await wait("the window is back") { !window.isMiniaturized && window.isVisible }
		await settle()
		check(isAt(window, 320, 220, 700, 500), "the window is where it was")
		window.performMiniaturize(nil)
		await wait("the menu minimizes it") { log.contains("command 0xf020 for 1") && window.isMiniaturized }
		await settle()
		window.deminiaturize(nil)
		await wait("the window is back again") { !window.isMiniaturized && window.isVisible }
		await settle()
	}

	private func moveLocally(_ window: RemoteWindow) async {
		window.setFrameOrigin(point(200, 200 + 500))
		await wait("the server learns that macOS moved the window") { log.contains("window 1 at 200,200 700x500") }
	}

	private func close(_ one: RemoteWindow, _ two: RemoteWindow) async {
		one.performClose(nil)
		await wait("the menu closes the window") { log.contains("closed 1") && !one.isVisible }
		await wait("the other window becomes active") { two.isKeyWindow }
		two.performClose(nil)
		await wait("the session ends with the last window") { end != nil }
		check(end?.error == nil, "that is no error (\(end?.error ?? "none"))")
	}

	private func startMissingProgram() async {
		connect("||missing")
		await wait("a program that does not exist ends the session", seconds: 10) { end != nil }
		check(end?.error != nil, "it says why: \(end?.error ?? "nothing")")
	}

	private var desktopWindow: NSWindow? { NSApp.windows.first { $0.isVisible && $0.contentView is DesktopView } }

	/// The server asks something before it starts the program. The user has to see that.
	private func answerQuestion() async {
		connect("||test", user: "question")
		guard await wait("the question of the server is visible", seconds: 10, until: { desktopWindow != nil }), let window = desktopWindow else { return }
		await settle()
		check(windows.isEmpty, "the program has not started yet")
		check(log.contains("the server asks"), "the server waits for an answer")
		await wait("it is in the picture") { pixel(window, 200, 200) == 0xFF4060A0 }
		var hasProgress = false
		let observer = NotificationCenter.default.addObserver(forName: NSWindow.didBecomeKeyNotification, object: nil, queue: nil) { notification in
			MainActor.assumeIsolated {
				if let key = NSApp.keyWindow, !(key is RemoteWindow), !(key.contentView is DesktopView) { hasProgress = true }
			}
		}
		defer { NotificationCenter.default.removeObserver(observer) }
		await clickMiddle(of: window)
		await wait("the program starts after the answer", seconds: 10) { log.contains("the user answers") && windows.count == 2 }
		check(desktopWindow == nil, "the question is gone")
		check(hasProgress, "the progress was visible until the program started")
		windows.forEach { $0.performClose(nil) }
		await wait("the session ends") { end != nil }
	}

	private func clickMiddle(of window: NSWindow) async {
		for type in [NSEvent.EventType.leftMouseDown, .leftMouseUp] {
			let event = NSEvent.mouseEvent(with: type, location: NSPoint(x: window.frame.width / 2, y: window.frame.height / 2), modifierFlags: [],
			                               timestamp: ProcessInfo.processInfo.systemUptime, windowNumber: window.windowNumber, context: nil, eventNumber: 0, clickCount: 1, pressure: 1)
			NSApp.postEvent(event!, atStart: false)
		}
	}

	/// The main color of the icon in the Dock. AppKit converts the exact color to that of its own color space.
	private var dockColor: String {
		guard let image = NSApp.applicationIconImage?.cgImage(forProposedRect: nil, context: nil, hints: nil),
		      let color = NSBitmapImageRep(cgImage: image).colorAt(x: image.width / 2, y: image.height / 2) else { return "none" }
		let parts = [("red", color.redComponent), ("green", color.greenComponent), ("blue", color.blueComponent)]
		let strong = parts.filter { $0.1 > 0.8 }
		return strong.count == 1 && parts.filter({ $0.1 < 0.4 }).count == 2 ? strong[0].0 : "another"
	}

	private func useDesktop() async {
		connect(nil)
		guard await wait("the desktop appears", seconds: 10, until: { desktopWindow != nil }), let window = desktopWindow, let view = window.contentView else { return }
		await settle()
		check(view.bounds.size == NSSize(width: 800, height: 600), "it has the wanted size")
		let width = Int(800 * scale), height = Int(600 * scale)
		var corners: [String] { [(5, height - 5), (width - 5, height - 5)].map { String(pixel(window, $0.0, $0.1), radix: 16) } }
		let shown = Date()
		await wait("the picture is complete and the right way up") { corners == ["ff00ff00", "ff0000ff"] }
		print("     after \(Int(Date().timeIntervalSince(shown) * 1000)) ms: \(corners.joined(separator: ", "))")

		func click(_ x: CGFloat, _ y: CGFloat) {
			for type in [NSEvent.EventType.leftMouseDown, .leftMouseUp] {
				let event = NSEvent.mouseEvent(with: type, location: view.convert(NSPoint(x: x, y: view.bounds.height - y), to: nil), modifierFlags: [],
				                               timestamp: ProcessInfo.processInfo.systemUptime, windowNumber: window.windowNumber, context: nil, eventNumber: 0, clickCount: 1, pressure: 1)
				NSApp.postEvent(event!, atStart: false)
			}
		}
		click(100, 50)
		await wait("the server gets the click at the right place") { log.contains("button 0x9000 at \(Int(100 * scale)),\(Int(50 * scale))") }

		/* Half the size: the picture shrinks, and the pointer has to follow. This server cannot resize. */
		window.setContentSize(NSSize(width: 400, height: 300))
		await settle()
		click(300, 200)
		await wait("so does a click into the smaller window") { log.contains("button 0x9000 at \(Int(600 * scale)),\(Int(400 * scale))") }
		window.performClose(nil)
		await wait("closing the window ends the session") { end != nil }
		check(end?.error == nil, "that is no error (\(end?.error ?? "none"))")
	}
}

final class ServerLog: @unchecked Sendable {
	private let lock = NSLock()
	private var data = Data()

	func add(_ more: Data) { lock.withLock { data.append(more) } }
	var text: String { lock.withLock { String(decoding: data, as: UTF8.self) } }
	func contains(_ line: String) -> Bool { text.contains(line) }
}

MainActor.assumeIsolated {
	let arguments = Array(CommandLine.arguments.dropFirst())
	guard arguments.count == 4, ["gfx", "legacy"].contains(arguments[3]) else {
		print("TestMacRemoteApp <RailTestServer> <certificate.pem> <key.pem> gfx|legacy")
		exit(EXIT_FAILURE)
	}
	setvbuf(stdout, nil, _IOLBF, 0)
	let app = NSApplication.shared
	app.setActivationPolicy(.regular)
	app.mainMenu = MainMenu.make()
	let test = RemoteAppTest(mode: arguments[3])
	DispatchQueue.main.async {
		app.activate(ignoringOtherApps: true)
		Task { exit(await test.run(arguments)) }
	}
	app.run()
}
