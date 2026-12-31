/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * Native macOS client: the form for a new connection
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

import SwiftUI
import UniformTypeIdentifiers

/// Asks for the server and what to open there.
struct ConnectionForm: View {
	@State var settings: ConnectionSettings
	let store: ConnectionStore
	let connect: (ConnectionSettings, _ password: String) -> Void

	@State private var password = ""
	@State private var choosesFile = false

	var body: some View {
		VStack(spacing: 0) {
			Form {
				server
				content
				options
			}
			.formStyle(.grouped)
			Divider()
			buttons
		}
		.frame(width: 480, height: 620)
		.fileImporter(isPresented: $choosesFile, allowedContentTypes: [.rdpFile]) { result in
			if case .success(let url) = result {
				settings.file = url
			}
		}
	}

	private var server: some View {
		Section("Server") {
			if let file = settings.file {
				LabeledContent("File") {
					HStack {
						Text(file.lastPathComponent)
						Button("Remove", systemImage: "xmark.circle.fill") { settings.file = nil }
							.labelStyle(.iconOnly)
							.buttonStyle(.plain)
					}
				}
			}
			TextField("Computer", text: $settings.host, prompt: Text(settings.file == nil ? "server.example.com" : "from the file"))
			TextField("User name", text: $settings.user, prompt: Text("asked for if needed"))
			SecureField("Password", text: $password, prompt: Text("asked for if needed"))
			TextField("Domain", text: $settings.domain, prompt: Text("optional"))
			TextField("Gateway", text: $settings.gateway, prompt: Text("optional"))
		}
	}

	private var content: some View {
		Section("Open") {
			Picker("Show", selection: $settings.mode) {
				Text("The whole desktop").tag(ConnectionSettings.Mode.desktop)
				Text("A single program (RemoteApp)").tag(ConnectionSettings.Mode.remoteApp)
			}
			switch settings.mode {
			case .desktop:
				Toggle("Full screen", isOn: $settings.isFullScreen)
				if !settings.isFullScreen {
					LabeledContent("Size") {
						HStack {
							TextField("Width", value: $settings.width, format: .number.grouping(.never))
							Text("×")
							TextField("Height", value: $settings.height, format: .number.grouping(.never))
						}
						.labelsHidden()
						.frame(width: 160)
					}
				}
			case .remoteApp:
				TextField("Program", text: $settings.program, prompt: Text("||notepad"))
					.help("The alias of a published program after two bars, or the path of a program on the server")
				TextField("Arguments", text: $settings.programArguments, prompt: Text("optional"))
			}
		}
	}

	private var options: some View {
		Section("Options") {
			Toggle("Play sound on this Mac", isOn: $settings.playsSound)
			Toggle("Share the clipboard", isOn: $settings.sharesClipboard)
			TextField("More", text: $settings.extraArguments, prompt: Text("arguments of xfreerdp"))
				.help("For example /drive:home,/Users/me or /cert:tofu")
		}
	}

	private var buttons: some View {
		HStack {
			Menu("Recent") {
				ForEach(Array(store.recent.enumerated()), id: \.offset) { _, recent in
					Button(recent.summary) { settings = recent }
				}
			}
			.disabled(store.recent.isEmpty)
			.fixedSize()
			Button("Open File…") { choosesFile = true }
			Spacer()
			Button("Connect") { connect(settings, password) }
				.keyboardShortcut(.defaultAction)
				.disabled(!settings.isComplete)
		}
		.padding()
	}
}

extension UTType {
	static var rdpFile: UTType { UTType(filenameExtension: "rdp") ?? .data }
}
