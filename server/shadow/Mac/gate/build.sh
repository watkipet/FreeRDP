#!/bin/bash
# Builds rdp-gate, rdp-greeter, rdp-credssp, rdp-kerberos and rdp-session, and collects the server. Output: ./out
# Run build-server.sh first.
set -euo pipefail
cd "$(dirname "$0")"; . ./settings.sh; O=out; S=$FREERDP_SRC; B=$FREERDP_BUILD; N=$KRB5_BUILD; K=$KRB5/lib; C=$DEPS/lib
rm -rf $O; mkdir -p $O/bin $O/lib
W=(-O2 -g -std=gnu11 -Wall -Wextra -Wno-unused-function -mmacosx-version-min=15.0 "-ffile-prefix-map=$PWD/=" "-DSITE_DOMAIN=\"$DOMAIN\"")
WINPR=(); while IFS= read -r l; do WINPR+=("$l"); done < <(find "$N/winpr" -name 'libwinpr*.a' ! -name '*tools*')
clang "${W[@]}" rdp-gate.c -o $O/bin/rdp-gate
clang "${W[@]}" rdp-session.c -o $O/bin/rdp-session
clang "${W[@]}" rdp-kerberos.c -o $O/bin/rdp-kerberos -I"$S/winpr/include" -I"$N/winpr/include" "${WINPR[@]}" \
  "$K/libkrb5.a" "$K/libk5crypto.a" "$K/libcom_err.a" "$K/libkrb5support.a" "$C/libssl.a" "$C/libcrypto.a" -lresolv -lz \
  -framework CoreFoundation -framework Foundation -framework Security -framework IOKit
clang "${W[@]}" rdp-credssp.c -o $O/bin/rdp-credssp -I"$DEPS/include" "$C/libssl.a" "$C/libcrypto.a" -framework CoreFoundation
for l in libfreerdp3.3 libwinpr3.3 libfreerdp-shadow3.3 libfreerdp-shadow-subsystem3.3 libfreerdp-server3.3 libwinpr-tools3.3; do cp -L "$FREERDP_INSTALL/lib/$l.dylib" $O/lib/; done
clang "${W[@]}" rdp-greeter.c -o $O/bin/rdp-greeter -I"$S/include" -I"$B/include" -I"$S/winpr/include" -I"$B/winpr/include" -I"$DEPS/include" \
  $O/lib/libfreerdp3.3.dylib $O/lib/libwinpr3.3.dylib "$C/libcrypto.a" -Wl,-rpath,@loader_path/../lib \
  -framework CoreText -framework CoreGraphics -framework CoreFoundation -framework IOKit -framework OpenDirectory
for p in gate session kerberos credssp greeter; do strip -S $O/bin/rdp-$p; done   # the debug information stays in the .dSYM folders
bash sign.sh $O/bin/rdp-session local.rdp-session; cp "$SIGNING"/local.rdp-session.{csreq,txt} $O/
cp "$FREERDP_INSTALL/bin/freerdp-shadow-cli" $O/bin/; codesign --verify --strict -v $O/bin/freerdp-shadow-cli   # signed by build-server.sh
