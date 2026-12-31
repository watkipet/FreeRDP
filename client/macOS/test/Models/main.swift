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

MainActor.assumeIsolated {
	testSecrets()
	testArguments()
	testShortcuts()
}
