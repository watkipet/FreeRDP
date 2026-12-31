/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * Native macOS client: the recent connections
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
import Observation

/// Remembers the last connections, without passwords.
@MainActor
@Observable
final class ConnectionStore {
	private(set) var recent: [ConnectionSettings] = []

	private let defaults: UserDefaults
	private static let key = "RecentConnections"
	private static let limit = 10

	init(defaults: UserDefaults = .standard) {
		self.defaults = defaults
		if let data = defaults.data(forKey: Self.key) {
			recent = (try? JSONDecoder().decode([ConnectionSettings].self, from: data)) ?? []
		}
	}

	func add(_ connection: ConnectionSettings) {
		let settings = connection.withoutSecrets
		recent.removeAll { $0 == settings }
		recent.insert(settings, at: 0)
		recent = Array(recent.prefix(Self.limit))
		defaults.set(try? JSONEncoder().encode(recent), forKey: Self.key)
	}
}

extension ConnectionSettings {
	/// How the list of recent connections calls it.
	var summary: String {
		let server = host.trimmed.isEmpty ? (file?.lastPathComponent ?? "") : host.trimmed
		return mode == .remoteApp && !program.trimmed.isEmpty ? "\(program.trimmed) on \(server)" : server
	}
}
