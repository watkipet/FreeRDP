/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * Native macOS client: the state of a connection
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

import Observation

/// The state of a connection as far as the progress window shows it.
@MainActor
@Observable
final class SessionModel {
	enum Question {
		case credentials(RDPCredentialQuestion)
		case trust(RDPCertificateQuestion)
		case message(RDPMessageQuestion)
	}

	let title: String
	var status: String
	var question: Question?

	init(title: String) {
		self.title = title
		status = "Connecting to \(title)…"
	}
}
