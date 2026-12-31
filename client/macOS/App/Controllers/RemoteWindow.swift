/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * Native macOS client: a window without a frame of its own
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

/// The frame and the title bar are part of the remote picture, so the window has none of its own.
final class RemoteWindow: NSPanel {
	let isPopup: Bool
	var requestClose: () -> Void = {}
	var requestMinimize: () -> Void = {}

	init(isPopup: Bool) {
		self.isPopup = isPopup
		super.init(contentRect: .zero, styleMask: isPopup ? [.borderless, .nonactivatingPanel] : [.borderless, .miniaturizable],
		           backing: .buffered, defer: false)
		isReleasedWhenClosed = false
		isOpaque = false
		backgroundColor = .clear
		hasShadow = true
		hidesOnDeactivate = false
		isFloatingPanel = false
		becomesKeyOnlyIfNeeded = false
		animationBehavior = .none
		tabbingMode = .disallowed
		/* Said explicitly, or clicks would pass through transparent pixels such as the invisible
		 * edges for resizing. */
		ignoresMouseEvents = false
		isExcludedFromWindowsMenu = isPopup
		collectionBehavior = isPopup ? [.transient, .ignoresCycle, .fullScreenAuxiliary] : [.managed, .participatesInCycle, .fullScreenNone]
	}

	override var canBecomeKey: Bool { !isPopup }
	override var canBecomeMain: Bool { !isPopup }

	/// The server knows where the window belongs.
	override func constrainFrameRect(_ frameRect: NSRect, to screen: NSScreen?) -> NSRect { frameRect }

	/* AppKit refuses these for a window without buttons. */
	override func performClose(_ sender: Any?) { requestClose() }
	override func performMiniaturize(_ sender: Any?) { requestMinimize() }

	override func validateUserInterfaceItem(_ item: any NSValidatedUserInterfaceItem) -> Bool {
		switch item.action {
		case #selector(performClose(_:)), #selector(performMiniaturize(_:)):
			return !isPopup
		default:
			return super.validateUserInterfaceItem(item)
		}
	}
}
