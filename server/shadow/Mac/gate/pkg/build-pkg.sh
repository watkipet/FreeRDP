#!/bin/bash
# Builds the installer package of the remote desktop service and of FreeRDP.app, the client: pkg/dist/rdp-gate-VERSION.pkg
# usage: build-pkg.sh [VERSION]       SIGN="Developer ID Installer: ..." signs it, if this Mac has such a certificate
# Run ../build-server.sh and ../build-client.sh first. Doesn't need root.
set -euo pipefail
cd "$(dirname "$0")/.."; . ./settings.sh; cd pkg; umask 022
V=${1:-1.0.0}; ID=local.rdp-gate.pkg; O=../out; W=work; T=$W/root; D=$T/usr/local/rdp-gate; C=$W/client; A=$C/Applications/FreeRDP.app
[[ $V =~ ^[0-9]+(\.[0-9]+)*$ ]] || { echo "version: numbers and dots only"; exit 1; }
bash ../build.sh > build.log 2>&1 || { tail -20 build.log; exit 1; }
for f in $O/lib/*.dylib; do cmp "$f" "$FREERDP_INSTALL/lib/$(basename "$f")"; done

rm -rf $W; mkdir -p $C/Applications $D/{bin,lib,etc,licenses} $T/Library/{LaunchDaemons,LaunchAgents} $W/{resources,scripts} dist
for p in freerdp-shadow-cli rdp-credssp rdp-gate rdp-greeter rdp-kerberos rdp-session; do install -m 755 $O/bin/$p $D/bin/$p; done
install -m 755 $O/lib/*.dylib $D/lib/
install -m 755 check.sh ../uninstall.sh $D/
fill ../krb5.conf.in > $D/etc/krb5.conf
fill ../local.rdp-gate.plist.in > $T/Library/LaunchDaemons/local.rdp-gate.plist
install -m 644 ../local.rdp-kerberos.plist $T/Library/LaunchDaemons/
install -m 644 ../local.rdp-session.plist $T/Library/LaunchAgents/
install -m 644 "$FREERDP_SRC/LICENSE" $D/licenses/FreeRDP.txt
for l in OpenSSL MIT-Kerberos Opus; do install -m 644 "$LICENSES/$l.txt" $D/licenses/; done
plutil -lint -s $T/Library/Launch*/*.plist

cp -R "$CLIENT_BUILD/client/macOS/App/FreeRDP.app" $A
rm -f $A/Contents/MacOS/*.d   # a list of files for Ninja
strip -S -x $A/Contents/MacOS/FreeRDP
cp -R $D/licenses $A/Contents/Resources/
xattr -cr $A; bash ../sign.sh $A com.freerdp.macos ../client.entitlements; codesign --verify --strict --deep $A

# macOS ties the privacy permissions to this signature, so every version has to carry the same one
codesign --verify --strict -R $O/local.rdp-session.txt $D/bin/rdp-session
codesign --verify --strict $D/bin/freerdp-shadow-cli
# nothing private, and nothing that needs a library of the Mac it was built on
[ -z "$(find $T $C -name '*.key' -o -name '*.crt' -o -name '*keychain*' -o -name '*.dSYM')" ]
if otool -L $D/bin/* $D/lib/* $A/Contents/MacOS/* | grep '^	' | grep -vE '^	(@rpath|@loader_path|/usr/lib|/System)/'; then echo "needs a library outside macOS"; exit 1; fi
# The programs may only look for files where root alone can write: no folder of the user who built them
if grep -rlF "$HOME/" $T $C; then echo "has a folder of $HOME compiled in: see DEPS and KRB5 in README.md"; exit 1; fi
xattr -cr $T

for f in preinstall postinstall; do fill scripts/$f.in > $W/scripts/$f; done; chmod 755 $W/scripts/*
pkgbuild --quiet --root $T --identifier $ID --version $V --install-location / --ownership recommended --scripts $W/scripts $W/rdp-gate.pkg
pkgbuild --quiet --root $C --component-plist client.plist --identifier local.freerdp-client.pkg --version $V --install-location / --ownership recommended $W/freerdp-client.pkg
fill distribution.xml.in > $W/distribution.xml
for f in resources/*.html.in; do fill "$f" > $W/resources/$(basename "$f" .in); done
if grep -rn "@[A-Z_]*@" $T/Library $D/etc $W/scripts $W/resources $W/distribution.xml; then echo "not filled in"; exit 1; fi
P=dist/rdp-gate-$V.pkg
productbuild --quiet --distribution $W/distribution.xml --package-path $W --resources $W/resources ${SIGN:+--sign "$SIGN"} $P
rm -rf $W; ls -l $P; shasum -a 256 $P; pkgutil --check-signature $P || true
