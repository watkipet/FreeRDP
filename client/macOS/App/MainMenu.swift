/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * Native macOS client: the menu bar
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

/// Command-C and its relatives press the keys that mean the same on Windows.
@MainActor
enum MainMenu {
	static func make() -> NSMenu {
		let menu = NSMenu()
		add(application(), to: menu)
		add(file(), to: menu)
		add(edit(), to: menu)
		add(remote(), to: menu)
		add(view(), to: menu)
		let window = window()
		add(window, to: menu)
		NSApp.windowsMenu = window
		return menu
	}

	private static func add(_ submenu: NSMenu, to menu: NSMenu) {
		let item = NSMenuItem()
		item.submenu = submenu
		menu.addItem(item)
	}

	private static func item(_ title: String, _ action: Selector, _ key: String = "", _ modifiers: NSEvent.ModifierFlags = .command, tag: Int = 0) -> NSMenuItem {
		let item = NSMenuItem(title: title, action: action, keyEquivalent: key)
		item.keyEquivalentModifierMask = modifiers
		item.tag = tag
		return item
	}

	private static func application() -> NSMenu {
		let menu = NSMenu()
		menu.addItem(item("About FreeRDP", #selector(NSApplication.orderFrontStandardAboutPanel(_:))))
		menu.addItem(.separator())
		menu.addItem(item("Hide FreeRDP", #selector(NSApplication.hide(_:)), "h"))
		menu.addItem(item("Hide Others", #selector(NSApplication.hideOtherApplications(_:)), "h", [.command, .option]))
		menu.addItem(item("Show All", #selector(NSApplication.unhideAllApplications(_:))))
		menu.addItem(.separator())
		menu.addItem(item("Quit FreeRDP", #selector(NSApplication.terminate(_:)), "q"))
		return menu
	}

	private static func file() -> NSMenu {
		let menu = NSMenu(title: "File")
		menu.addItem(item("New Connection", #selector(AppDelegate.newConnection(_:)), "n"))
		menu.addItem(item("Open…", #selector(AppDelegate.openDocument(_:)), "o"))
		menu.addItem(.separator())
		menu.addItem(item("Close", #selector(NSWindow.performClose(_:)), "w"))
		return menu
	}

	/* The text fields of the form understand these, RemoteView translates them. */
	private static func edit() -> NSMenu {
		let menu = NSMenu(title: "Edit")
		menu.addItem(item("Undo", #selector(RemoteView.undo(_:)), "z"))
		menu.addItem(item("Redo", #selector(RemoteView.redo(_:)), "z", [.command, .shift]))
		menu.addItem(.separator())
		menu.addItem(item("Cut", #selector(NSText.cut(_:)), "x"))
		menu.addItem(item("Copy", #selector(NSText.copy(_:)), "c"))
		menu.addItem(item("Paste", #selector(NSText.paste(_:)), "v"))
		menu.addItem(item("Select All", #selector(NSText.selectAll(_:)), "a"))
		return menu
	}

	private static func remote() -> NSMenu {
		let shortcut = #selector(RemoteView.sendRemoteShortcut(_:))
		let menu = NSMenu(title: "Remote")
		menu.addItem(item("Save", shortcut, "s", tag: 0x01))
		menu.addItem(item("Print…", shortcut, "p", tag: 0x23))
		menu.addItem(item("Find…", shortcut, "f", tag: 0x03))
		menu.addItem(.separator())
		menu.addItem(item("Send Ctrl+Alt+Delete", #selector(RemoteView.sendSecureAttention(_:))))
		return menu
	}

	private static func view() -> NSMenu {
		let menu = NSMenu(title: "View")
		menu.addItem(item("Enter Full Screen", #selector(NSWindow.toggleFullScreen(_:)), "f", [.command, .control]))
		return menu
	}

	private static func window() -> NSMenu {
		let menu = NSMenu(title: "Window")
		menu.addItem(item("Minimize", #selector(NSWindow.performMiniaturize(_:)), "m"))
		menu.addItem(item("Bring All to Front", #selector(NSApplication.arrangeInFront(_:))))
		return menu
	}
}

/// What the Edit menu means on the server
extension RemoteView {
	@objc func undo(_ sender: Any?) { session.sendControlShortcut(0x06) } // Z
	@objc func redo(_ sender: Any?) { session.sendControlShortcut(0x10) } // Y
	@objc func cut(_ sender: Any?) { session.sendControlShortcut(0x07) } // X
	@objc func copy(_ sender: Any?) { session.sendControlShortcut(0x08) } // C
	@objc func paste(_ sender: Any?) { session.sendControlShortcut(0x09) } // V
	override func selectAll(_ sender: Any?) { session.sendControlShortcut(0x00) } // A
}
