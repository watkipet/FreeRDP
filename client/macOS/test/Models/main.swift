/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * Native macOS client: tests of the models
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
import Carbon.HIToolbox

@MainActor
func verify(_ isRight: Bool, _ what: String, line: Int = #line) {
	if !isRight {
		print("line \(line): \(what)")
		exit(EXIT_FAILURE)
	}
}

@MainActor
func testSecrets() {
	var settings = ConnectionSettings()
	settings.host = "server"
	settings.gateway = "gate,u:me,p:secret"
	settings.extraArguments = "/p:secret +fonts /gateway:g:gate,p:secret,d:x /smartcard-logon:cert:a,pin:1234 \"/drive:My Files,/tmp\" /proxy:http://a:secret@b /gp:secret -p secret --gp secret /dynamic-resolution"
	let stored = settings.withoutSecrets
	verify(stored.gateway == "gate,u:me", stored.gateway)
	verify(stored.extraArguments == "+fonts /gateway:g:gate,d:x /smartcard-logon:cert:a \"/drive:My Files,/tmp\" /dynamic-resolution", stored.extraArguments)

	/* and through the store */
	let name = "TestMacModels-\(ProcessInfo.processInfo.processIdentifier)"
	let defaults = UserDefaults(suiteName: name)!
	defer { defaults.removePersistentDomain(forName: name) }
	ConnectionStore(defaults: defaults).add(settings)
	let file = "\(defaults.dictionaryRepresentation()["RecentConnections"].map { String(decoding: $0 as! Data, as: UTF8.self) } ?? "")"
	verify(file.contains("server") && !file.contains("secret") && !file.contains("1234"), file)
	verify(ConnectionStore(defaults: defaults).recent == [stored], "the list comes back")

	/* nothing to hide, nothing changed */
	settings.gateway = ""
	settings.extraArguments = "  /f   +fonts "
	verify(settings.withoutSecrets == settings, "harmless settings stay as they are")
}

@MainActor
func testArguments() {
	var settings = ConnectionSettings()
	settings.host = " server "
	settings.user = "me"
	settings.sharesClipboard = false
	settings.playsSound = false
	settings.extraArguments = "/drive:\"My Files\",/tmp"
	verify(settings.arguments == ["FreeRDP", "/v:server", "/u:me", "/w:1280", "/h:800", "-clipboard", "/drive:My Files,/tmp"], "\(settings.arguments)")
	verify(settings.isComplete, "a host is enough for a desktop")
	settings.mode = .remoteApp
	verify(!settings.isComplete, "a RemoteApp needs a program")
}

@MainActor
func layout(_ id: String) -> Data? {
	let filter = [kTISPropertyInputSourceID as String: id] as CFDictionary
	guard let list = TISCreateInputSourceList(filter, true)?.takeRetainedValue() as? [TISInputSource], let source = list.first,
	      let data = TISGetInputSourceProperty(source, kTISPropertyUnicodeKeyLayoutData) else { return nil }
	return Unmanaged<CFData>.fromOpaque(data).takeUnretainedValue() as Data
}

@MainActor
func testShortcuts() {
	func check(_ id: String, _ character: Character, _ code: Int?) {
		guard let data = layout("com.apple.keylayout.\(id)") else {
			print("no layout \(id), skipping")
			return
		}
		let found = KeyboardLayout.keyCode(for: character, layout: data)
		verify(found == code.map(UInt16.init), "\(character) on \(id) is \(String(describing: found))")
	}
	check("US", "z", kVK_ANSI_Z)
	check("German", "z", kVK_ANSI_Y)
	check("German", "y", kVK_ANSI_Z)
	check("French", "a", kVK_ANSI_Q)
	check("French", "z", kVK_ANSI_W)
	check("Russian", "c", nil)
	verify(KeyboardLayout.keyCode(for: "c") != nil, "there is always a key for Copy")
}

/// A rounded rectangle with a faint shadow around it, as Windows draws menus
@MainActor
func menu(alpha: UInt8, gray: UInt8) -> IOSurface {
	let width = 504, height = 600, left = 22, top = 6, right = 482, bottom = 560, radius = 16
	let surface = IOSurface(properties: [.width: width, .height: height, .bytesPerElement: 4, .pixelFormat: 0x42475241])!
	surface.lock(options: [], seed: nil)
	defer { surface.unlock(options: [], seed: nil) }
	let pixels = surface.baseAddress.assumingMemoryBound(to: UInt8.self)
	for y in 0 ..< height {
		for x in 0 ..< width {
			let dx = max(left + radius - x, x - (right - 1 - radius), 0), dy = max(top + radius - y, y - (bottom - 1 - radius), 0)
			let isInside = dx * dx + dy * dy <= radius * radius
			let pixel = pixels + y * surface.bytesPerRow + x * 4
			for channel in 0 ..< 3 {
				pixel[channel] = isInside ? UInt8(Int(gray) * Int(alpha) / 255) : 0
			}
			pixel[3] = isInside ? alpha : 40
		}
	}
	return surface
}

@MainActor
func testBackdrop() {
	let light = TranslucentShape(menu(alpha: 217, gray: 249))
	verify(light.map { [$0.left, $0.top, $0.right, $0.bottom] } == [22, 6, 482, 560], "the blur leaves out the shadow: \(String(describing: light))")
	verify(light.map { (12 ... 16).contains($0.radius) } == true, "and has the same corners")
	verify(light?.isDark == false, "a light menu")
	verify(TranslucentShape(menu(alpha: 217, gray: 40))?.isDark == true, "a dark menu")
	verify(TranslucentShape(menu(alpha: 255, gray: 249)) == nil, "nothing to blur behind an opaque menu")
	verify(TranslucentShape(menu(alpha: 60, gray: 249)) == nil, "nor behind something faint")
}

@MainActor
func testProgramIcon() throws {
	let folder = FileManager.default.temporaryDirectory.appendingPathComponent("TestMacModels-\(UUID().uuidString)")
	try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
	defer { try? FileManager.default.removeItem(at: folder) }
	let file = folder.appendingPathComponent("My Program.rdp")
	verify(ProgramIcon.beside(file) == nil, "no icon, no problem")

	/* An .ico file is a header and here a single PNG. */
	let picture = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: 256, pixelsHigh: 256, bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false,
	                               colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0)!
	let png = picture.representation(using: .png, properties: [:])!
	var icon = Data([0, 0, 1, 0, 1, 0, 0, 0, 0, 0, 1, 0, 32, 0])
	for value in [UInt32(png.count), 22] {
		withUnsafeBytes(of: value.littleEndian) { icon.append(contentsOf: $0) }
	}
	let icoFile = folder.appendingPathComponent("My Program.ico")
	try (icon + png).write(to: icoFile)
	verify(ProgramIcon.beside(file)?.representations.map(\.pixelsWide).max() == 256, "the large icon beside the file")

	try Data("no icon".utf8).write(to: icoFile)
	verify(ProgramIcon.beside(file) == nil, "a broken icon is ignored")
}

try MainActor.assumeIsolated {
	testBackdrop()
	try testProgramIcon()
	testSecrets()
	testArguments()
	testShortcuts()
}
