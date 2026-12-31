/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * Native macOS client: what the user can enter about a connection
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

import Foundation

/// What the user enters in the connection form.
struct ConnectionSettings: Codable, Equatable {
	enum Mode: String, Codable, CaseIterable, Identifiable {
		case desktop
		case remoteApp

		var id: Self { self }
	}

	/// A file whose settings apply where the form says nothing.
	var file: URL?
	var host = ""
	var user = ""
	var domain = ""
	var gateway = ""

	var mode = Mode.desktop
	var program = ""
	var programArguments = ""

	var isFullScreen = false
	var width = 1280
	var height = 800

	var playsSound = true
	var sharesClipboard = true
	/// Further arguments of xfreerdp, separated by spaces, with quotes where needed.
	var extraArguments = ""

	var isComplete: Bool {
		(!host.trimmed.isEmpty || file != nil) && (mode == .desktop || !program.trimmed.isEmpty || file != nil)
	}

	/// The arguments xfreerdp would need for the same connection.
	var arguments: [String] {
		var result = ["FreeRDP"]
		if let file {
			result.append(file.path)
		}
		func add(_ name: String, _ value: String) {
			if !value.trimmed.isEmpty {
				result.append("/\(name):\(value.trimmed)")
			}
		}
		add("v", host)
		add("u", user)
		add("d", domain)
		add("gateway:g", gateway)

		if mode == .desktop {
			if isFullScreen {
				result.append("/f")
			} else if file == nil {
				result += ["/w:\(width)", "/h:\(height)"]
			}
		}
		if playsSound {
			result.append("/sound")
		}
		if !sharesClipboard {
			result.append("-clipboard")
		}
		return result + Self.split(extraArguments)
	}

	func request(password: String) -> RDPConnectionRequest {
		let request = RDPConnectionRequest()
		request.arguments = arguments
		request.password = password
		if mode == .remoteApp {
			request.remoteAppProgram = program.trimmed
			request.remoteAppArguments = programArguments.trimmed
		}
		return request
	}

	/// Splits a line at spaces. Double quotes keep spaces together.
	static func split(_ line: String) -> [String] {
		var result: [String] = []
		var current = ""
		var isQuoted = false
		var hasCurrent = false
		for character in line {
			if character == "\"" {
				isQuoted.toggle()
				hasCurrent = true
			} else if character.isWhitespace && !isQuoted {
				if hasCurrent {
					result.append(current)
				}
				current = ""
				hasCurrent = false
			} else {
				current.append(character)
				hasCurrent = true
			}
		}
		if hasCurrent {
			result.append(current)
		}
		return result
	}
}

extension String {
	var trimmed: String { trimmingCharacters(in: .whitespacesAndNewlines) }
}
