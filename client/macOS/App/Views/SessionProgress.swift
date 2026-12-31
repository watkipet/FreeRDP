/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * Native macOS client: progress and questions while connecting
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

/// Shows that a connection is being made and asks what it needs to know.
struct SessionProgress: View {
	let model: SessionModel
	let cancel: () -> Void

	var body: some View {
		Group {
			switch model.question {
			case .credentials(let question):
				CredentialPrompt(question: question, cancel: cancel) { model.question = nil }
					.id(ObjectIdentifier(question))
			case .trust(let question):
				TrustPrompt(question: question) { model.question = nil }
			case .message(let question):
				MessagePrompt(question: question) { model.question = nil }
			case nil:
				HStack(spacing: 12) {
					ProgressView().controlSize(.small)
					Text(model.status)
					Spacer(minLength: 24)
					Button("Cancel", action: cancel).keyboardShortcut(.cancelAction)
				}
			}
		}
		.padding(20)
		.frame(width: 440)
		.fixedSize(horizontal: false, vertical: true)
	}
}

private struct CredentialPrompt: View {
	let question: RDPCredentialQuestion
	let cancel: () -> Void
	let done: () -> Void

	@State private var user = ""
	@State private var domain = ""
	@State private var password = ""

	private var title: String {
		switch question.kind {
		case .gateway: "Sign in to the gateway \(question.host)"
		case .pin: "Enter the PIN of the smart card"
		default: "Sign in to \(question.host)"
		}
	}

	var body: some View {
		VStack(alignment: .leading, spacing: 16) {
			Text(title).font(.headline)
			Form {
				if question.kind != .pin {
					TextField("User name", text: $user)
					TextField("Domain", text: $domain, prompt: Text("optional"))
				}
				SecureField(question.kind == .pin ? "PIN" : "Password", text: $password)
			}
			HStack {
				Spacer()
				Button("Cancel", action: cancel).keyboardShortcut(.cancelAction)
				Button("Sign In") {
					question.answer(withUser: user, domain: domain, password: password)
					done()
				}
				.keyboardShortcut(.defaultAction)
				.disabled(question.kind != .pin && user.isEmpty)
			}
		}
		.onAppear {
			user = question.user
			domain = question.domain
		}
	}
}

private struct TrustPrompt: View {
	let question: RDPCertificateQuestion
	let done: () -> Void

	var body: some View {
		VStack(alignment: .leading, spacing: 12) {
			Label(title, systemImage: question.isChanged ? "exclamationmark.octagon.fill" : "exclamationmark.triangle.fill")
				.font(.headline)
				.foregroundStyle(question.isChanged ? .red : .primary)
			Text(explanation).fixedSize(horizontal: false, vertical: true)
			Grid(alignment: .leadingFirstTextBaseline, verticalSpacing: 4) {
				row("Issued to", question.commonName.isEmpty ? question.subject : question.commonName)
				row("Issued by", question.issuer)
				row("Fingerprint", question.fingerprint)
				if question.isChanged {
					row("Before", question.oldFingerprint)
				}
			}
			.font(.callout)
			HStack {
				Button("Always Trust") { answer(.always) }
				Spacer()
				Button("Cancel") { answer(.reject) }.keyboardShortcut(.cancelAction)
				Button("Connect Once") { answer(.once) }
			}
		}
	}

	private var title: String {
		question.isChanged ? "The identity of \(question.host) has changed" : "The identity of \(question.host) is unknown"
	}

	private var explanation: String {
		if question.isChanged {
			return "Another certificate was trusted before. Somebody may be intercepting the connection. Only continue if you know why the certificate is new."
		}
		if question.isMismatch {
			return "The certificate was issued to another name. Compare the fingerprint before you continue."
		}
		return "This Mac cannot verify the certificate. Compare the fingerprint before you continue."
	}

	private func row(_ name: String, _ value: String) -> some View {
		GridRow {
			Text(name).foregroundStyle(.secondary)
			Text(value).textSelection(.enabled)
		}
	}

	private func answer(_ answer: RDPCertificateAnswer) {
		question.answer(answer)
		done()
	}
}

private struct MessagePrompt: View {
	let question: RDPMessageQuestion
	let done: () -> Void

	var body: some View {
		VStack(alignment: .leading, spacing: 16) {
			Text("Message of the gateway").font(.headline)
			ScrollView {
				Text(question.text).textSelection(.enabled).frame(maxWidth: .infinity, alignment: .leading)
			}
			.frame(maxHeight: 240)
			HStack {
				Spacer()
				if question.needsConsent {
					Button("Decline") { answer(false) }.keyboardShortcut(.cancelAction)
				}
				Button(question.needsConsent ? "Accept" : "Continue") { answer(true) }
					.keyboardShortcut(.defaultAction)
			}
		}
	}

	private func answer(_ accepted: Bool) {
		question.answer(accepted)
		done()
	}
}
