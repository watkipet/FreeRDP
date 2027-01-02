# Remote desktop service for a Mac in an Active Directory domain

People connect to one Mac from Windows with Remote Desktop Connection (`mstsc`) and their domain account.
Each gets their own desktop session, several at once, and nobody has to be an administrator. It is built
around FreeRDP's shadow server for macOS.

| Program | What it does |
|---|---|
| `rdp-gate` | Listens on ports 3389 and 3390, finds out who connects, passes the connection on |
| `rdp-credssp` | Network Level Authentication, so that Windows asks for the password itself |
| `rdp-kerberos` | Accepts the Kerberos login with the Mac's computer account; the only one that can use its keys |
| `rdp-greeter` | Creates a session, through macOS's own Screen Sharing, for a user who has none |
| `rdp-session` | Runs in each session and starts that user's `freerdp-shadow-cli` |

The comment at the top of each source file says how it works and what it trusts.

The package also contains `FreeRDP.app`, the client ([client/macOS](../../../../client/macOS/README.md)). Whoever
installs it chooses one of the two or both. Only the service needs a Mac in a domain.

## Needs

- To run: an Intel Mac with macOS 15 or later, joined to the domain, with Screen Sharing switched on. A
  session can only be created while somebody is logged in at the Mac; the screen may be locked.
- To build: Xcode with Swift 6, CMake, Ninja, pkg-config, and these static libraries for macOS 15:
  - OpenSSL 3.6 (`no-shared --prefix=/usr/local/rdp-gate --openssldir=/usr/local/rdp-gate/ssl`) and Opus 1.6, in `DEPS`;
  - MIT Kerberos 1.22 in `KRB5`, configured with `--prefix=/usr/local/rdp-gate --enable-static --disable-shared --without-system-verto
    --without-tls-impl --with-crypto-impl=builtin --disable-pkinit --disable-nls --sysconfdir=/usr/local/rdp-gate/etc`
    and `CFLAGS="-O2 -mmacosx-version-min=15.0 -fno-common"`.
  OpenSSL and Kerberos look for modules and settings in the folder they were configured for, so that has to be one
  that only root can write to. Install them with `make install DESTDIR=...`, move the result to `DEPS` and `KRB5`,
  and set `prefix` in `bin/krb5-config` and `lib/pkgconfig/*.pc` to where it is.
- Their licence texts in `LICENSES`, for the package.

## Build and install

```sh
cp site.conf.example site.conf      # then set DOMAIN; git ignores site.conf
./build-server.sh                   # FreeRDP, from this source tree
./build-client.sh                   # FreeRDP.app, from this source tree
./pkg/build-pkg.sh 1.0.0            # pkg/dist/rdp-gate-1.0.0.pkg
sudo installer -pkg pkg/dist/rdp-gate-1.0.0.pkg -target /
sudo /usr/local/rdp-gate/check.sh   # says what is still to do
```

To install only one of them without the Installer window, write the choices to a file with
`installer -showChoicesXML -pkg ...`, change them and pass the file to `installer -applyChoiceChangesXML`.

Then, once on each Mac with the service: allow `/usr/local/rdp-gate/bin/rdp-session` under Screen & System Audio Recording and
under Accessibility, and add people with `sudo dseditgroup -o edit -a NAME -t user rdp-users`. The package has
macOS register the service name `TERMSRV` on the Mac's computer account in Active Directory.

`site.conf` holds everything that belongs to one site. The package contains the domain name, so a package is for
one domain. Keep the `SIGNING` folder private and use it for every version: macOS ties the privacy permissions
to that certificate.

## Known limits

- Domains lock accounts after wrong passwords. Greeter and server allow 2 attempts each and then wait; check
  that this fits your domain (`ATTEMPTS` in `rdp-greeter.c`, `MAC_SHADOW_LOGIN_ATTEMPTS` in `mac_shadow.c`).
- Not tried on Apple silicon; the package refuses to install there.

Licensed under the Apache License 2.0, like FreeRDP.
