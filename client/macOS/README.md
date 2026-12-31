# Native macOS client

`FreeRDP.app` shows remote desktops and RemoteApps with AppKit and SwiftUI. It needs neither X11 nor
SDL. It is separate from `client/Mac`, the older Objective-C client, which has no RemoteApp support.

## Build

Requires macOS 14 or later, Xcode with Swift 6, and Ninja or the Xcode generator (Swift does not work
with makefiles).

```sh
cmake -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0 \
  -DBUILD_SHARED_LIBS=OFF \
  -DWITH_INTERNAL_MD4=ON -DWITH_INTERNAL_MD5=ON -DWITH_INTERNAL_RC4=ON \
  -DWITH_CLIENT_MACOS=ON -DWITH_X11=OFF -DWITH_CLIENT_SDL=OFF -DWITH_CLIENT_MAC=OFF
cmake --build build --target freerdp-macos-app
open build/client/macOS/App/FreeRDP.app
```

Keep the `WITH_INTERNAL_*` options: signing in with a password (NTLM) needs MD4 and RC4, which OpenSSL 3
does not provide by default. Without them the connection to Windows ends with "The connection transport
layer failed".

With `BUILD_SHARED_LIBS=OFF` and static dependencies (OpenSSL) the application needs nothing but
macOS. With shared libraries it only runs where these are. Add `-DCHANNEL_URBDRC=OFF` if libusb is not
installed. The build does not sign the application for other computers.

## Use

Without arguments a form asks for the connection. It also opens `.rdp` files. From a terminal the
arguments are those of `xfreerdp`:

```sh
FreeRDP.app/Contents/MacOS/FreeRDP /v:server /u:user /app:program:'||notepad'
```

The server only sends small icons of a RemoteApp. For a sharp one in the Dock, keep an `.ico` file with
the same name beside the `.rdp` file, as RemoteApp Tool does.

## Structure

| Directory | Contents | Language |
|---|---|---|
| `App/Models` | what the user enters, the state of a connection | Swift |
| `App/Views` | SwiftUI forms, AppKit views for the remote picture | Swift |
| `App/Controllers` | windows; pass messages between views and session | Swift |
| `Bridge` | `RDPSession`, the only thing Swift sees of the rest | Objective-C++ |
| `Backend` | connection, frames, input, clipboard; no AppKit | C++ |
| `../rail` | RemoteApp logic, shared with the X11 client | C++ |

`RailController` in `client/rail` handles the RemoteApp protocol for every windowing system. It calls
the interface `RailWindowSystem`, which `X11RailWindowSystem` (`client/X11`) and `MacRailWindowSystem`
(`Backend`) implement. CMake decides which of them is built; there are no platform conditionals in the
code.

The session runs on a thread of its own. `RDPSession` calls its delegate on the main thread.

## Tests

`ctest -R 'TestMac|TestClientRail'` runs the tests that need no screen.

`TestMacRemoteApp` clicks and types its way through a RemoteApp on `RailTestServer`, which needs no
Windows. It is built with `-DBUILD_TESTING=ON -DWITH_SERVER=ON` and shows windows for some seconds. It
does not move the pointer, but it needs the focus.

```sh
openssl req -x509 -newkey rsa:2048 -nodes -subj /CN=localhost -keyout key.pem -out cert.pem
build/client/macOS/App/TestMacRemoteApp build/client/rail/test/RailTestServer cert.pem key.pem gfx
build/client/macOS/App/TestMacRemoteApp build/client/rail/test/RailTestServer cert.pem key.pem legacy
```

## Not supported yet

- notification area icons and the language bar of a RemoteApp
- input methods: keys are sent as scan codes, not as text
- full screen on more than one screen
- files on the clipboard (text and images work)
- signing in with Entra ID
- choosing between several smart cards: the first one is used
- saving passwords
